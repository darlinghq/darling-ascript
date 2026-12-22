// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Built-in commands: "count", "run", "log" and the pure-computation commands of the
// Standard Additions (round, random number, offset, ASCII character/number, current
// date, time to GMT, do shell script).  Commands that touch the system go through Host.
// Behaviour follows the StandardAdditions dictionary descriptions and the AppleScript
// Language Guide's "Commands Reference"; details follow black-box observation.

#include "runtime.h"
#include "text.h"

#include <cmath>
#include <random>

namespace as {

namespace {

// Mac OS Roman high half (0x80-0xFF) as Unicode, from the public Unicode mapping table
// for the Mac Roman encoding.
const char16_t kMacRoman[128] = {
	0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9, 0x00E8,
	0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC,
	0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8,
	0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8,
	0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153,
	0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
	0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, 0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4,
	0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7,
};

} // namespace

std::optional<Value> Interpreter::evalCommand(const NodeP& n)
{
	const std::string& name = n->name;
	auto label = [&](const char* l) -> NodeP {
		for (auto& p : n->labels)
			if (p.first == l) return p.second;
		return nullptr;
	};
	auto fin = [&](const Value& v) -> std::optional<Value> {
		setCur(n.get());
		return v;
	};

	if (name == "count") {
		Value target;
		if (!n->kids[0]) {
			target = implicitTarget();
		} else if (n->kids[0]->k == NK::Filter) {
			// the filter reaches the command as a reference, so failing to resolve it is
			// an error of the whole command
			setCur(n.get());
			target = deref(evalFilter(n->kids[0]));
		} else {
			target = eval(n->kids[0]);
		}
		FourCC cls = n->code ? n->code : fcc("cobj");
		return fin(Value::integer(count(target, cls, n.get())));
	}
	if (name == "log") {
		Value v = n->kids[0] ? eval(n->kids[0]) : Value::text("");
		host_->log(humanForm(v));
		return std::nullopt;
	}
	if (name == "run") {
		Value target = n->kids[0] ? deref(eval(n->kids[0])) : implicitTarget();
		if (target.type != VT::Script)
			failAt(n.get(), -1708, sourceForm(target) + " doesn’t understand the “run” message.");
		return runScript(target.script, RunOptions());
	}
	if (name == "current date")
		return fin(Value::date(std::floor(host_->now())));
	if (name == "time to GMT")
		return fin(Value::integer(host_->gmtOffset()));
	if (name == "display dialog")
		return fin(displayDialog(n.get()));
	if (name == "choose folder")
		return fin(chooseFolder(n.get()));
	if (name == "do shell script") {
		Value arg = eval(n->kids[0]);
		std::string cmd;
		try {
			cmd = toText(arg);
		} catch (ScriptError&) {
			failAt(n.get(), -1700, "Can’t make " + sourceForm(arg) + " into type text.");
		}
		bool alter = true;
		if (NodeP a = label("altering line endings")) alter = toBool(eval(a));
		ShellResult r = host_->runShell(cmd);
		if (r.status != 0) {
			std::string msg = r.err;
			while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r')) msg.pop_back();
			if (msg.empty()) msg = "The command exited with a non-zero status.";
			failAt(n.get(), r.status, msg);
		}
		std::string out = r.out;
		if (alter) {
			if (!out.empty() && out.back() == '\n') out.pop_back();
			for (auto& c : out) if (c == '\n') c = '\r';
		}
		return fin(Value::text(out));
	}
	if (name == "ASCII character") {
		long long c = toInteger(eval(n->kids[0]));
		if (c < 0 || c > 255) failAt(n.get(), -1720, "Invalid range.");
		char32_t u = c < 128 ? char32_t(c) : char32_t(kMacRoman[c - 128]);
		return fin(Value::text(utf8Encode(u)));
	}
	if (name == "ASCII number") {
		std::string s = toText(eval(n->kids[0]));
		std::u32string u = utf8Decode(s);
		if (u.empty()) return fin(Value::integer(0));
		char32_t c = u[0];
		if (c < 128) return fin(Value::integer(c));
		for (int k = 0; k < 128; k++)
			if (kMacRoman[k] == c) return fin(Value::integer(128 + k));
		// not representable in Mac OS Roman: the base letter if the character has one
		std::string base = utf8Encode(c);
		for (char32_t a = 'A'; a <= 'z'; a++) {
			if (!((a >= 'A' && a <= 'Z') || (a >= 'a' && a <= 'z'))) continue;
			if (textEquals(utf8Encode(a), base, kConsiderCase) ) return fin(Value::integer(a));
		}
		return fin(Value::integer('?'));
	}
	if (name == "random number") {
		static std::mt19937_64 rng;
		if (!rngSeeded_) { rng.seed(host_->randomSeed()); rngSeeded_ = true; }
		if (NodeP s = label("seed")) rng.seed((unsigned long long) toInteger(eval(s)));
		Value lo, hi;
		bool range = false;
		if (n->kids[0]) { lo = Value::integer(0); hi = deref(eval(n->kids[0])); range = true; hi = coerce(hi, fcc("nmbr")); }
		if (NodeP f = label("from")) { lo = coerce(eval(f), fcc("nmbr")); range = true; if (!label("to")) hi = Value::integer(kMaxInt); }
		if (NodeP t = label("to")) { hi = coerce(eval(t), fcc("nmbr")); range = true; if (lo.type == VT::Missing) lo = Value::integer(0); }
		if (!range) {
			std::uniform_real_distribution<double> d(0.0, 1.0);
			return fin(Value::real(d(rng)));
		}
		if (lo.type == VT::Integer && hi.type == VT::Integer) {
			long long a = std::min(lo.i, hi.i), b = std::max(lo.i, hi.i);
			std::uniform_int_distribution<long long> d(a, b);
			return fin(Value::integer(d(rng)));
		}
		double a = std::min(lo.num(), hi.num()), b = std::max(lo.num(), hi.num());
		std::uniform_real_distribution<double> d(a, b);
		return fin(Value::real(d(rng)));
	}
	if (name == "round") {
		// The parameter is a real; text converts with "." as the decimal separator
		// whatever the locale (observed on macOS 26 with a decimal-comma region).
		Value arg = deref(eval(n->kids[0]));
		double x;
		if (arg.type == VT::Text) {
			char* end = nullptr;
			std::string t = arg.str();
			x = strtod(t.c_str(), &end);
			if (t.empty() || *end) x = toNumber(arg);
		} else {
			x = toNumber(arg);
		}
		std::string mode = "to nearest";
		if (NodeP m = label("rounding")) mode = m->lit.str();
		double r;
		if (mode == "up") r = std::ceil(x);
		else if (mode == "down") r = std::floor(x);
		else if (mode == "toward zero") r = std::trunc(x);
		else if (mode == "as taught in school") r = std::round(x);
		else r = std::nearbyint(x);
		if (std::fabs(r) <= kMaxInt) return fin(Value::integer((long long) r));
		// QUIRK: results beyond the integer range wrap to 32 bits and come back as a real
		// (round 1.0E+10 gives 1.410065408E+9).  Not documented.  Evidence: black-box
		// observation on macOS 26.7.3 (tier 2).  Test: corpus commands/round_large.
		long long wrapped = (long long) (int32_t) (uint32_t) (unsigned long long) (long long) r;
		return fin(Value::real(double(wrapped)));
	}
	if (name == "offset") {
		Value a = deref(eval(n->kids[0]));
		Value b = deref(eval(label("in")));
		auto str = [&](const Value& v) {
			if (v.type == VT::List || v.type == VT::Record) failAt(n.get(), -1700, "Can’t make " + sourceForm(v) + " into type string.");
			return toText(v);
		};
		std::string needle = str(a), hay = str(b);
		if (needle.empty()) return fin(Value::integer(0));
		size_t pos = findText(hay, needle, flags_, 0, nullptr);
		if (pos == std::string::npos) return fin(Value::integer(0));
		return fin(Value::integer((long long) characterSpans(hay.substr(0, pos)).size() + 1));
	}
	failAt(n.get(), -1708, "«script» doesn’t understand the “" + name + "” message.");
}

Value Interpreter::dialogParameter(const Node* n, const char* label)
{
	for (auto& p : n->labels)
		if (p.first == label) return deref(eval(p.second));
	return Value::missing();
}

static bool hasParameter(const Node* n, const char* label)
{
	for (auto& p : n->labels)
		if (p.first == label) return true;
	return false;
}

Value Interpreter::displayDialog(const Node* n)
{
	DialogRequest request;
	// without a direct parameter the command is sent to the current application
	if (!n->kids[0])
		failAt(n, -1700, "Can’t make current application into type string.");
	request.text = toText(deref(eval(n->kids[0])));
	if (hasParameter(n, "default answer")) {
		request.hasAnswer = true;
		request.answer = toText(dialogParameter(n, "default answer"));
	}
	if (hasParameter(n, "hidden answer"))
		request.hiddenAnswer = dialogParameter(n, "hidden answer").i != 0;
	if (hasParameter(n, "with title"))
		request.title = toText(dialogParameter(n, "with title"));
	if (hasParameter(n, "with icon")) {
		Value icon = dialogParameter(n, "with icon");
		std::string name = icon.type == VT::Text ? icon.str() : "";
		if (name == "stop" || (icon.type == VT::Integer && icon.i == 0)) request.icon = DialogRequest::Stop;
		else if (name == "note" || (icon.type == VT::Integer && icon.i == 1)) request.icon = DialogRequest::Note;
		else if (name == "caution" || (icon.type == VT::Integer && icon.i == 2)) request.icon = DialogRequest::Caution;
	}
	if (hasParameter(n, "giving up after"))
		request.giveUpSeconds = double(toInteger(dialogParameter(n, "giving up after")));

	if (hasParameter(n, "buttons")) {
		Value list = dialogParameter(n, "buttons");
		if (list.type == VT::List)
			for (const Value& item : list.list->items)
				request.buttons.push_back(toText(deref(item)));
		else
			request.buttons.push_back(toText(list));
		if (request.buttons.size() > 3)
			failAt(n, -50, "Maximum of 3 buttons allowed.");
	} else {
		request.buttons = {"Cancel", "OK"};
	}
	// a button given by its name or its number
	auto button = [&](const char* label) {
		Value v = dialogParameter(n, label);
		if (v.type == VT::Integer) {
			if (v.i >= 1 && v.i <= (long long) request.buttons.size()) return int(v.i);
		} else {
			std::string wanted = toText(v);
			for (size_t k = 0; k < request.buttons.size(); k++)
				if (request.buttons[k] == wanted) return int(k + 1);
		}
		failAt(n, -50, "Specified button does not exist.");
	};
	if (hasParameter(n, "default button"))
		request.defaultButton = button("default button");
	if (hasParameter(n, "cancel button"))
		request.cancelButton = button("cancel button");
	else
		// a button named "Cancel" cancels the dialog
		for (size_t k = 0; k < request.buttons.size(); k++)
			if (request.buttons[k] == "Cancel") request.cancelButton = int(k + 1);

	DialogReply reply;
	setCur(n);
	UIStatus status = host_->displayDialog(request, reply);
	if (status == UIStatus::Unavailable)
		failAt(n, -1713, "No user interaction allowed.");
	if (status == UIStatus::Cancelled || (request.cancelButton && reply.button == request.cancelButton))
		failAt(n, -128, userCancelledMessage());

	Value record = Value::newRecord();
	auto add = [&](FourCC code, Value v) {
		RecordKey key;
		key.code = code;
		record.rec->fields.push_back({key, std::move(v)});
	};
	bool chose = reply.button >= 1 && reply.button <= (int) request.buttons.size();
	add(fcc("bhit"), Value::text(chose ? request.buttons[reply.button - 1] : ""));
	if (request.hasAnswer)
		add(fcc("ttxt"), Value::text(reply.answer));
	if (request.giveUpSeconds > 0)
		add(fcc("gavu"), Value::boolean(!chose));
	return record;
}

Value Interpreter::chooseFolder(const Node* n)
{
	ChooseFolderRequest request;
	if (hasParameter(n, "with prompt"))
		request.prompt = toText(dialogParameter(n, "with prompt"));
	if (hasParameter(n, "default location")) {
		Value v = dialogParameter(n, "default location");
		request.defaultLocation = v.type == VT::Alias || v.type == VT::File ? v.str() : toText(v);
	}
	auto flag = [&](const char* label) { return hasParameter(n, label) && dialogParameter(n, label).i != 0; };
	request.invisibles = flag("invisibles");
	request.multiple = flag("multiple selections allowed");
	request.packageContents = flag("showing package contents");

	std::vector<std::string> paths;
	setCur(n);
	UIStatus status = host_->chooseFolder(request, paths);
	if (status == UIStatus::Unavailable)
		failAt(n, -1713, "No user interaction allowed.");
	if (status == UIStatus::Cancelled || paths.empty())
		failAt(n, -128, userCancelledMessage());

	std::vector<Value> folders;
	for (std::string path : paths) {
		// the path of a folder ends in a slash
		if (path.empty() || path.back() != '/') path += '/';
		folders.push_back(Value::file(VT::Alias, std::move(path)));
	}
	return request.multiple ? Value::newList(std::move(folders)) : folders.front();
}

} // namespace as
