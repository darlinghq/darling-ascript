// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Coercions, operators and element/property access on the built-in value classes.
// The rules follow the "Coercion (Object Conversion)" and "Operators Reference" chapters
// of the AppleScript Language Guide; details it leaves open follow black-box
// observation (corpus/).

#include "runtime.h"
#include "parser.h"
#include "text.h"

#include <cfenv>
#include <cmath>
#include <cstdlib>

namespace as {

namespace {

std::string lowerStr(const std::string& s)
{
	std::u32string u = utf8Decode(s);
	for (auto& c : u) c = simpleLower(c);
	return utf8Encode(u);
}

std::string trim(const std::string& s)
{
	size_t b = 0, e = s.size();
	while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) b++;
	while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) e--;
	return s.substr(b, e - b);
}

// Parses a number from text using the locale's decimal separator.
bool parseNumber(const std::string& in, char decimal, double* out, bool* isInt)
{
	std::string s = trim(in);
	if (s.empty()) { *out = 0; *isInt = true; return true; }
	size_t i = 0;
	std::string norm;
	if (s[i] == '+' || s[i] == '-') norm += s[i++];
	bool digits = false, dot = false;
	while (i < s.size() && isdigit((unsigned char) s[i])) { norm += s[i++]; digits = true; }
	if (i < s.size() && s[i] == decimal) {
		dot = true;
		norm += '.';
		i++;
		while (i < s.size() && isdigit((unsigned char) s[i])) { norm += s[i++]; digits = true; }
	}
	if (!digits) return false;
	if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
		norm += 'e';
		i++;
		if (i < s.size() && (s[i] == '+' || s[i] == '-')) norm += s[i++];
		bool ed = false;
		while (i < s.size() && isdigit((unsigned char) s[i])) { norm += s[i++]; ed = true; }
		if (!ed) return false;
	}
	if (i != s.size()) return false;
	*out = strtod(norm.c_str(), nullptr);
	*isInt = !dot && std::floor(*out) == *out && std::fabs(*out) <= 2147483647.0;
	return true;
}

FourCC classOf(const Value& v)
{
	switch (v.type) {
		case VT::Integer: return fcc("long");
		case VT::Real: return fcc("doub");
		case VT::Text: return fcc("ctxt");
		case VT::Boolean: return fcc("bool");
		case VT::List: return fcc("list");
		case VT::Record: return fcc("reco");
		case VT::Date: return fcc("ldt ");
		case VT::Class: return fcc("pcls");
		case VT::Constant: return fcc("enum");
		case VT::Missing: return fcc("pcls");
		case VT::Null: return fcc("pcls");
		case VT::Reference: return fcc("obj ");
		case VT::Script: return fcc("scpt");
		case VT::Handler: return fcc("hand");
		case VT::Alias: return fcc("alis");
		case VT::File: return fcc("furl");
		case VT::Data: return fcc("rdat");
	}
	return fcc("****");
}

bool classMatches(const Value& v, FourCC cls)
{
	switch (cls) {
		case fcc("cobj"): case fcc("****"): return true;
		case fcc("nmbr"): return v.type == VT::Integer || v.type == VT::Real;
		case fcc("TEXT"): case fcc("utxt"): case fcc("ctxt"): case fcc("citm"): return v.type == VT::Text;
		default: return classOf(v) == cls;
	}
}

std::string typeName(FourCC cls)
{
	const Term* t = termByCode(cls);
	if (cls == fcc("TEXT") || cls == fcc("utxt")) return cls == fcc("utxt") ? "Unicode text" : "string";
	if (cls == fcc("utf8")) return "«class utf8»";
	if (t) return t->name;
	return "«class " + fourCCString(cls) + "»";
}

std::string shellQuote(const std::string& s)
{
	std::string out = "'";
	for (char c : s) {
		if (c == '\'') out += "'\\''";
		else out += c;
	}
	return out + "'";
}

// Month constants count from 1 (January), weekdays from 1 (Sunday).
int calendarIndex(FourCC c)
{
	static const char* const names[] = {"jan ", "feb ", "mar ", "apr ", "may ", "jun ", "jul ", "aug ", "sep ", "oct ", "nov ", "dec ",
		"sun ", "mon ", "tue ", "wed ", "thu ", "fri ", "sat "};
	for (int k = 0; k < 19; k++) {
		FourCC x = (FourCC(uint8_t(names[k][0])) << 24) | (FourCC(uint8_t(names[k][1])) << 16) | (FourCC(uint8_t(names[k][2])) << 8) | FourCC(uint8_t(names[k][3]));
		if (x == c) return k < 12 ? k + 1 : k - 11;
	}
	return 0;
}

} // namespace

Value deepCopy(const Value& v)
{
	switch (v.type) {
		case VT::List: {
			Value c = Value::newList();
			for (auto& i : v.list->items) c.list->items.push_back(deepCopy(i));
			return c;
		}
		case VT::Record: {
			Value c = Value::newRecord();
			for (auto& f : v.rec->fields) c.rec->fields.push_back({f.first, deepCopy(f.second)});
			return c;
		}
		case VT::Date:
			return Value::date(*v.d);
		case VT::Script: {
			Value c = v;
			auto s = std::make_shared<ScriptObject>(*v.script);
			for (auto& p : s->props) {
				auto b = std::make_shared<Box>(*p.second);
				b->v = deepCopy(b->v);
				p.second = b;
			}
			c.script = s;
			return c;
		}
		default:
			return v;
	}
}

// ---- dereferencing ----

Value Interpreter::deref(const Value& v)
{
	Value x = v;
	int guard = 0;
	while (x.type == VT::Reference && guard++ < 100)
		x = resolveRef(*x.ref);
	return x;
}

static Node specNode(const RefData& r)
{
	Node n;
	n.k = NK::Element;
	n.code = r.elemClass;
	n.name = r.elemName;
	switch (r.form) {
		case RefForm::Index: n.form = ElemForm::Index; break;
		case RefForm::Range: n.form = ElemForm::Range; break;
		case RefForm::Every: n.form = ElemForm::Every; break;
		case RefForm::Middle: n.form = ElemForm::Middle; break;
		case RefForm::Some: n.form = ElemForm::Some; break;
		case RefForm::Id: n.form = ElemForm::Id; break;
		default: break;
	}
	return n;
}

Value Interpreter::resolveRef(const RefData& r)
{
	if (r.form == RefForm::Variable) {
		if (!r.box->defined) fail(-2753, "The variable " + r.varName + " is not defined.");
		return r.box->v;
	}
	Value cont = r.containerRef ? resolveRef(*r.containerRef) : r.container;
	if (r.form == RefForm::Property)
		return getProperty(cont, r.prop, r.prop.code ? "" : lowerStr(r.prop.label), nullptr);
	auto n = std::make_shared<Node>(specNode(r));
	return getElement(cont, n, r.key, r.key2);
}

void Interpreter::setRef(const RefData& r, const Value& v)
{
	if (r.form == RefForm::Variable) {
		r.box->v = v;
		r.box->defined = true;
		return;
	}
	Value cont = deref(r.containerRef ? resolveRef(*r.containerRef) : r.container);
	if (r.form == RefForm::Property) {
		setProperty(cont, r.prop, r.prop.code ? "" : lowerStr(r.prop.label), v, nullptr);
		return;
	}
	if (r.form == RefForm::Index && cont.type == VT::List && r.elemClass == fcc("cobj")) {
		long long n = (long long) cont.list->items.size();
		long long i = toInteger(r.key);
		if (i < 0) i += n + 1;
		if (i >= 1 && i <= n) { cont.list->items[i - 1] = v; return; }
	}
	fail(-10006, "Can’t set " + sourceForm(Value{}) + " to " + sourceForm(v) + ".");
}

// ---- coercion ----

std::vector<std::string> Interpreter::tidList()
{
	std::vector<std::string> out;
	if (tid_.type == VT::List) {
		for (auto& i : tid_.list->items) out.push_back(toText(i));
	} else {
		out.push_back(toText(tid_));
	}
	return out;
}

Value Interpreter::coerce(const Value& in, FourCC cls)
{
	if (cls == fcc("obj ")) {
		if (in.type == VT::Reference) return in;
		cantMake(in, "reference");
	}
	Value v = deref(in);
	switch (cls) {
		case fcc("****"): case fcc("cobj"):
			return v;
		case fcc("ctxt"): case fcc("TEXT"): case fcc("utxt"): case fcc("utf8"): case fcc("cha "): {
			switch (v.type) {
				case VT::Text: return v;
				case VT::Integer: return Value::text(std::to_string(v.i));
				case VT::Real: return Value::text(formatRealAsText(v.r, locale_.decimal));
				case VT::Boolean: return Value::text(v.i ? "true" : "false");
				case VT::Class: case VT::Constant: case VT::Missing: case VT::Null:
					if (v.type == VT::Null) break;
					return Value::text(humanForm(v));
				case VT::Date: return Value::text(formatDate(*v.d));
				case VT::File: case VT::Alias: return Value::text(posixToHFS(v.str()));
				case VT::List: {
					std::vector<std::string> tids = tidList();
					std::string sep = tids.empty() ? "" : tids[0];
					std::string out;
					for (size_t i = 0; i < v.list->items.size(); i++) {
						if (i) out += sep;
						out += toText(v.list->items[i]);
					}
					return Value::text(out);
				}
				default: break;
			}
			cantMake(v, cls == fcc("utxt") ? "Unicode text" : cls == fcc("TEXT") ? "string" : "text");
		}
		case fcc("long"): {
			switch (v.type) {
				case VT::Integer: return v;
				case VT::Real: {
					if (!(std::fabs(v.r) <= 2147483647.0)) cantMake(v, "integer");
					return Value::integer((long long) std::nearbyint(v.r));
				}
				case VT::Boolean: return Value::integer(v.i ? 1 : 0);
				case VT::Class: {
					int k = calendarIndex(FourCC(v.i));
					if (k) return Value::integer(k);
					break;
				}
				case VT::Text: {
					double d; bool isInt;
					if (!parseNumber(v.str(), locale_.decimal, &d, &isInt) || !(std::fabs(d) <= 2147483647.0)) cantMake(v, "integer");
					return Value::integer((long long) std::nearbyint(d));
				}
				case VT::List:
					if (v.list->items.size() == 1) {
						try { return coerce(v.list->items[0], cls); } catch (ScriptError&) {}
					}
					break;
				default: break;
			}
			cantMake(v, "integer");
		}
		case fcc("doub"): {
			switch (v.type) {
				case VT::Integer: return Value::real(double(v.i));
				case VT::Real: return v;
				case VT::Text: {
					double d; bool isInt;
					if (!parseNumber(v.str(), locale_.decimal, &d, &isInt)) cantMake(v, "real");
					return Value::real(d);
				}
				case VT::List:
					if (v.list->items.size() == 1) {
						try { return coerce(v.list->items[0], cls); } catch (ScriptError&) {}
					}
					break;
				default: break;
			}
			cantMake(v, "real");
		}
		case fcc("nmbr"): {
			switch (v.type) {
				case VT::Integer: case VT::Real: return v;
				case VT::Class: {
					int k = calendarIndex(FourCC(v.i));
					if (k) return Value::integer(k);
					break;
				}
				case VT::Text: {
					double d; bool isInt;
					if (!parseNumber(v.str(), locale_.decimal, &d, &isInt)) cantMake(v, "number");
					return isInt ? Value::integer((long long) d) : Value::real(d);
				}
				case VT::List:
					if (v.list->items.size() == 1) {
						try { return coerce(v.list->items[0], cls); } catch (ScriptError&) {}
					}
					break;
				default: break;
			}
			cantMake(v, "number");
		}
		case fcc("bool"): {
			switch (v.type) {
				case VT::Boolean: return v;
				case VT::Integer:
					if (v.i == 0 || v.i == 1) return Value::boolean(v.i == 1);
					break;
				case VT::Text: {
					std::string l = lowerStr(v.str());
					if (l == "true" || l == "yes") return Value::boolean(true);
					if (l == "false" || l == "no") return Value::boolean(false);
					break;
				}
				case VT::List:
					if (v.list->items.size() == 1) {
						try { return coerce(v.list->items[0], cls); } catch (ScriptError&) {}
					}
					break;
				default: break;
			}
			cantMake(v, "boolean");
		}
		case fcc("list"): {
			if (v.type == VT::List) return v;
			if (v.type == VT::Record) {
				Value l = Value::newList();
				for (auto& f : v.rec->fields) l.list->items.push_back(f.second);
				return l;
			}
			return Value::newList({v});
		}
		case fcc("reco"):
			if (v.type == VT::Record) return v;
			cantMake(v, "record");
		case fcc("ldt "): {
			if (v.type == VT::Date) return v;
			if (v.type == VT::Text) {
				bool ok;
				double secs = parseDate(v.str(), host_->now(), &ok);
				if (ok) return Value::date(secs);
			}
			cantMake(v, "date");
		}
		case fcc("furl"): case fcc("file"):
			if (v.type == VT::File) return v;
			if (v.type == VT::Text) return Value::file(VT::File, v.str());
			cantMake(v, typeName(cls));
		default:
			if (classOf(v) == cls) return v;
			cantMake(v, typeName(cls));
	}
}

std::string Interpreter::toText(const Value& v)
{
	return coerce(v, fcc("ctxt")).str();
}

double Interpreter::toNumber(const Value& v)
{
	return coerce(v, fcc("nmbr")).num();
}

long long Interpreter::toInteger(const Value& v)
{
	return coerce(v, fcc("long")).i;
}

bool Interpreter::toBool(const Value& in)
{
	Value v = deref(in);
	if (v.type == VT::Boolean) return v.i != 0;
	if (v.type == VT::List && v.list->items.size() == 1) return toBool(v.list->items[0]);
	cantMake(v, "boolean");
}

// ---- comparison ----

bool Interpreter::equals(const Value& a, const Value& b)
{
	if (a.isNumber() && b.isNumber()) return a.num() == b.num();
	if (a.type != b.type) return false;
	switch (a.type) {
		case VT::Text: return textEquals(a.str(), b.str(), flags_);
		case VT::Boolean: case VT::Class: case VT::Constant: return a.i == b.i;
		case VT::Missing: case VT::Null: return true;
		case VT::Date: return *a.d == *b.d;
		case VT::List: {
			if (a.list == b.list) return true;
			if (a.list->items.size() != b.list->items.size()) return false;
			for (size_t i = 0; i < a.list->items.size(); i++)
				if (!equals(a.list->items[i], b.list->items[i])) return false;
			return true;
		}
		case VT::Record: {
			if (a.rec->fields.size() != b.rec->fields.size()) return false;
			for (auto& f : a.rec->fields) {
				Value* o = b.rec->find(f.first);
				if (!o || !equals(f.second, *o)) return false;
			}
			return true;
		}
		case VT::Script: return a.script == b.script;
		case VT::Handler: return a.handler->def == b.handler->def;
		case VT::Reference: return a.ref == b.ref || (a.ref->box && a.ref->box == b.ref->box);
		case VT::File: case VT::Alias: case VT::Data: return a.str() == b.str();
		default: return false;
	}
}

int Interpreter::compare(const Value& ain, const Value& bin, const Node* n)
{
	(void) n;
	Value a = deref(ain), b = deref(bin);
	switch (a.type) {
		case VT::Integer: case VT::Real: {
			double x = a.num(), y = toNumber(b);
			return x < y ? -1 : x > y ? 1 : 0;
		}
		case VT::Text:
			return compareText(a.str(), toText(b), flags_);
		case VT::Date: {
			Value bd = coerce(b, fcc("ldt "));
			return *a.d < *bd.d ? -1 : *a.d > *bd.d ? 1 : 0;
		}
		case VT::List:
			if (a.list->items.size() == 1) return compare(a.list->items[0], b, n);
			break;
		case VT::Class: case VT::Constant: case VT::Missing:
			return compareText(humanForm(a), toText(b), flags_);
		default:
			break;
	}
	cantMake(a, "number, date or text");
}

bool Interpreter::contains(const Value& ain, const Value& bin)
{
	Value a = deref(ain), b = deref(bin);
	switch (a.type) {
		case VT::Text: {
			std::string needle = toText(b);
			if (needle.empty()) return true;
			return findText(a.str(), needle, flags_, 0, nullptr) != std::string::npos;
		}
		case VT::List: {
			std::vector<Value> sub = b.type == VT::List ? b.list->items : std::vector<Value>{b};
			auto& items = a.list->items;
			if (sub.empty()) return true;
			for (size_t i = 0; i + sub.size() <= items.size(); i++) {
				bool ok = true;
				for (size_t k = 0; k < sub.size(); k++)
					if (!equals(items[i + k], sub[k])) { ok = false; break; }
				if (ok) return true;
			}
			return false;
		}
		case VT::Record: {
			Value r = coerce(b, fcc("reco"));
			for (auto& f : r.rec->fields) {
				Value* o = a.rec->find(f.first);
				if (!o || !equals(*o, f.second)) return false;
			}
			return true;
		}
		default:
			break;
	}
	cantMake(a, "list, record or text");
}

bool Interpreter::startsWith(const Value& ain, const Value& bin, bool ends)
{
	Value a = deref(ain), b = deref(bin);
	if (a.type == VT::Text) {
		std::string s = toText(b);
		return ends ? textEndsWith(a.str(), s, flags_) : textStartsWith(a.str(), s, flags_);
	}
	if (a.type == VT::List) {
		std::vector<Value> sub = b.type == VT::List ? b.list->items : std::vector<Value>{b};
		auto& items = a.list->items;
		if (sub.size() > items.size()) return false;
		size_t off = ends ? items.size() - sub.size() : 0;
		for (size_t k = 0; k < sub.size(); k++)
			if (!equals(items[off + k], sub[k])) return false;
		return true;
	}
	cantMake(a, "list or text");
}

// ---- concatenation and arithmetic ----

Value Interpreter::concat(const Value& ain, const Value& bin)
{
	Value a = deref(ain), b = deref(bin);
	if (a.type == VT::Text) {
		if (b.type == VT::Record || b.type == VT::Script || b.type == VT::Handler)
			cantMake(b, "Unicode text");
		return Value::text(a.str() + toText(b));
	}
	if (a.type == VT::Record) {
		Value r = coerce(b, fcc("reco"));
		Value out = Value::newRecord();
		out.rec->fields = a.rec->fields;
		for (auto& f : r.rec->fields)
			if (!out.rec->find(f.first)) out.rec->fields.push_back(f);
		return out;
	}
	Value la = coerce(a, fcc("list"));
	Value lb = coerce(b, fcc("list"));
	Value out = Value::newList(la.list->items);
	for (auto& i : lb.list->items) out.list->items.push_back(i);
	return out;
}

static Value numberOperand(Interpreter* in, const Value& v)
{
	Value x = in->deref(v);
	if (x.isNumber() || x.type == VT::Date) return x;
	if (x.type == VT::List && x.list->items.size() == 1) return numberOperand(in, x.list->items[0]);
	return in->coerce(x, fcc("nmbr"));
}

Value Interpreter::arith(const std::string& op, const Value& ain, const Value& bin)
{
	Value a = numberOperand(this, ain);
	Value b = numberOperand(this, bin);
	if (a.type == VT::Date || b.type == VT::Date) {
		if (op == "+" && a.type == VT::Date && b.isNumber()) return Value::date(*a.d + std::round(b.num()));
		if (op == "+" && b.type == VT::Date && a.isNumber()) return Value::date(*b.d + std::round(a.num()));
		if (op == "-" && a.type == VT::Date && b.isNumber()) return Value::date(*a.d - std::round(b.num()));
		if (op == "-" && a.type == VT::Date && b.type == VT::Date) return Value::number(*a.d - *b.d);
		cantMake(b.type == VT::Date ? b : a, "number");
	}
	bool ints = a.type == VT::Integer && b.type == VT::Integer;
	double x = a.num(), y = b.num();
	auto divZero = [&]() {
		ScriptError e;
		e.number = -2701;
		e.message = Value::text("Can’t divide " + formatReal(x) + " by zero.");
		throw e;
	};
	auto tooLarge = [&]() {
		ScriptError e;
		e.number = -2702;
		e.message = Value::text("The result of a numeric operation was too large.");
		throw e;
	};
	auto real = [&](double r) {
		if (std::isinf(r) || std::isnan(r)) tooLarge();
		return Value::real(r);
	};
	if (op == "+" || op == "-") {
		if (ints) {
			long long r = op == "+" ? a.i + b.i : a.i - b.i;
			// Sums and differences of integers stay integers within 32 bits (observed).
			if (r >= INT32_MIN && r <= INT32_MAX) return Value::integer(r);
			return Value::real(double(r));
		}
		return real(op == "+" ? x + y : x - y);
	}
	if (op == "*") {
		if (ints) {
			long long r = a.i * b.i;
			if (r >= -kMaxInt && r <= kMaxInt) return Value::integer(r);
			return Value::real(double(r));
		}
		return real(x * y);
	}
	if (op == "/") {
		if (y == 0) divZero();
		return real(x / y);
	}
	if (op == "div") {
		if (y == 0) divZero();
		double q = std::trunc(x / y);
		if (std::fabs(q) <= 2147483647.0) return Value::integer((long long) q);
		return real(q);
	}
	if (op == "mod") {
		if (y == 0) divZero();
		if (ints) return Value::integer(a.i % b.i);
		return real(std::fmod(x, y));
	}
	if (op == "^") return real(std::pow(x, y));
	fail(-2700, "Unknown operator " + op);
}

// ---- element access ----

std::string Interpreter::describeSpec(const NodeP& n, const Value& k1, const Value& k2)
{
	std::string name = n->name;
	switch (n->form) {
		case ElemForm::Index: return name + " " + sourceForm(k1);
		case ElemForm::Range:
			if (name == "text") return "text " + sourceForm(k1) + " thru " + sourceForm(k2);
			return name + "s " + sourceForm(k1) + " thru " + sourceForm(k2);
		case ElemForm::Every: return "every " + name;
		case ElemForm::Last: return "last " + name;
		case ElemForm::Middle: return "middle " + name;
		case ElemForm::Some: return "some " + name;
		case ElemForm::Id: return name + " id " + sourceForm(k1);
		default: return name;
	}
}

static std::vector<std::string> splitText(Interpreter* in, const std::string& s)
{
	std::vector<std::string> delims = in->tidList();
	bool allEmpty = true;
	for (auto& d : delims) if (!d.empty()) allEmpty = false;
	std::vector<std::string> out;
	if (allEmpty) {
		for (auto& sp : characterSpans(s)) out.push_back(s.substr(sp.begin, sp.end - sp.begin));
		return out;
	}
	if (s.empty()) return out;
	size_t pos = 0;
	for (;;) {
		size_t best = std::string::npos, bestEnd = 0;
		for (auto& d : delims) {
			if (d.empty()) continue;
			size_t me;
			size_t f = findText(s, d, in->flags(), pos, &me);
			if (f != std::string::npos && (best == std::string::npos || f < best)) { best = f; bestEnd = me; }
		}
		if (best == std::string::npos) {
			out.push_back(s.substr(pos));
			break;
		}
		out.push_back(s.substr(pos, best - pos));
		pos = bestEnd;
	}
	return out;
}

static std::vector<Span> textSpans(Interpreter* in, const std::string& s, FourCC code)
{
	switch (code) {
		case fcc("cha "): case fcc("cobj"): return characterSpans(s);
		case fcc("cwor"): return wordSpans(s);
		case fcc("cpar"): return paragraphSpans(s);
		case fcc("citm"): {
			// spans of text items: recompute positions
			std::vector<Span> out;
			std::vector<std::string> delims = in->tidList();
			bool allEmpty = true;
			for (auto& d : delims) if (!d.empty()) allEmpty = false;
			if (allEmpty) return characterSpans(s);
			if (s.empty()) return out;
			size_t pos = 0;
			for (;;) {
				size_t best = std::string::npos, bestEnd = 0;
				for (auto& d : delims) {
					if (d.empty()) continue;
					size_t me;
					size_t f = findText(s, d, in->flags(), pos, &me);
					if (f != std::string::npos && (best == std::string::npos || f < best)) { best = f; bestEnd = me; }
				}
				if (best == std::string::npos) { out.push_back({pos, s.size()}); break; }
				out.push_back({pos, best});
				pos = bestEnd;
			}
			return out;
		}
	}
	return {};
}

Value Interpreter::getElement(const Value& contIn, const NodeP& n, const Value& k1, const Value& k2)
{
	Value cont = deref(contIn);
	auto cantGet = [&](const std::string& spec) {
		failAt(n.get(), -1728, "Can’t get " + spec + " of " + sourceForm(cont) + ".");
	};
	if (n->form == ElemForm::Id && n->code == fcc("cha ")) {
		Value k = deref(k1);
		std::u32string u;
		if (k.type == VT::List) {
			for (auto& i : k.list->items) u.push_back(char32_t(toInteger(i)));
		} else {
			u.push_back(char32_t(toInteger(k)));
		}
		return Value::text(utf8Encode(u));
	}
	if (n->form == ElemForm::Before || n->form == ElemForm::After) {
		Value rel = eval(n->kids[0]);
		ScriptError e;
		e.number = -1728;
		e.message = Value::text("Can’t get " + n->name + (n->form == ElemForm::After ? " after " : " before ") + sourceForm(rel) + ".");
		e.noRange = true;
		throw e;
	}
	if (cont.type == VT::Script) {
		if (cont.script->parent.type != VT::Script && cont.script->parent.type != VT::Missing)
			return getElement(cont.script->parent, n, k1, k2);
	}
	// Collect the candidate elements.
	std::vector<Value> elems;
	bool isText = false;
	std::vector<Span> spans;
	const std::string* str = nullptr;
	if (cont.type == VT::List) {
		for (auto& i : cont.list->items)
			if (classMatches(i, n->code)) elems.push_back(i);
	} else if (cont.type == VT::Record && n->code == fcc("cobj") && n->form == ElemForm::Every) {
		for (auto& f : cont.rec->fields) elems.push_back(f.second);
	} else if (cont.type == VT::Text && (n->code == fcc("cha ") || n->code == fcc("cwor") || n->code == fcc("cpar")
			|| n->code == fcc("citm") || n->code == fcc("cobj") || (n->code == fcc("ctxt") && (n->form == ElemForm::Range || n->form == ElemForm::RangeSpec)))) {
		isText = true;
		str = &cont.str();
		spans = textSpans(this, *str, n->code == fcc("ctxt") ? fcc("cha ") : n->code);
	} else {
		std::string spec = describeSpec(n, k1, k2);
		if (n->form == ElemForm::RangeSpec) spec = n->name;
		cantGet(spec);
	}
	long long count = isText ? (long long) spans.size() : (long long) elems.size();
	auto pick = [&](long long i) -> Value {
		if (isText) return Value::text(str->substr(spans[i].begin, spans[i].end - spans[i].begin));
		return elems[i];
	};
	auto index = [&](const Value& k) -> long long {
		Value kk = deref(k);
		if (kk.type == VT::Text) {
			double d; bool isInt;
			(void) isInt;
			return (long long) std::nearbyint(toNumber(kk)) + 0 * (long long) d;
		}
		return toInteger(kk);
	};
	switch (n->form) {
		case ElemForm::Index: case ElemForm::Last: case ElemForm::Middle: case ElemForm::Some: {
			long long i;
			if (n->form == ElemForm::Last) i = count;
			else if (n->form == ElemForm::Middle) i = (count + 1) / 2;
			else if (n->form == ElemForm::Some) i = count ? 1 + (long long) (rand() % count) : 0;
			else i = index(k1);
			if (i < 0) i += count + 1;
			if (i < 1 || i > count) {
				std::string spec = describeSpec(n, k1, k2);
				if (n->form == ElemForm::Index && n->kids.size() == 1 && n->kids[0]->k == NK::Literal && !n->kids[0]->lit.isNumber())
					spec = describeSpec(n, k1, k2);
				cantGet(spec);
			}
			return pick(i - 1);
		}
		case ElemForm::Every: {
			Value l = Value::newList();
			for (long long i = 0; i < count; i++) l.list->items.push_back(pick(i));
			return l;
		}
		case ElemForm::Range: case ElemForm::RangeSpec: {
			long long a, b;
			size_t byteA = 0, byteB = 0;
			bool bytes = false;
			if (n->form == ElemForm::RangeSpec) {
				// text from <spec> to <spec>
				auto locate = [&](const NodeP& spec, bool start) -> size_t {
					FourCC code = fcc("cha ");
					Value key;
					std::string nm = "character";
					if (spec->k == NK::Element) {
						code = spec->code;
						nm = spec->name;
						key = spec->kids.empty() ? Value::integer(1) : eval(spec->kids[0]);
					} else {
						key = eval(spec);
					}
					std::vector<Span> sp = textSpans(this, *str, code);
					long long i = toInteger(key);
					if (i < 0) i += (long long) sp.size() + 1;
					if (i < 1 || i > (long long) sp.size())
						cantGet("text from " + nm + " " + sourceForm(key));
					return start ? sp[i - 1].begin : sp[i - 1].end;
				};
				if (!isText) cantGet("text");
				byteA = locate(n->kids[0], true);
				byteB = locate(n->kids[1], false);
				bytes = true;
				if (byteB < byteA) std::swap(byteA, byteB);
				return Value::text(str->substr(byteA, byteB - byteA));
			}
			a = index(k1);
			b = index(k2);
			if (a < 0) a += count + 1;
			if (b < 0) b += count + 1;
			if (a > b) std::swap(a, b);
			(void) bytes;
			if (a < 1 || b > count) cantGet(describeSpec(n, k1, k2));
			if (isText && n->code == fcc("ctxt"))
				return Value::text(str->substr(spans[a - 1].begin, spans[b - 1].end - spans[a - 1].begin));
			Value l = Value::newList();
			for (long long i = a; i <= b; i++) l.list->items.push_back(pick(i - 1));
			return l;
		}
		default:
			break;
	}
	cantGet(describeSpec(n, k1, k2));
}

long long Interpreter::count(const Value& vin, FourCC cls, const Node* n)
{
	Value v = deref(vin);
	switch (v.type) {
		case VT::List: {
			long long c = 0;
			for (auto& i : v.list->items) if (classMatches(i, cls)) c++;
			return c;
		}
		case VT::Text:
			if (cls == fcc("cobj") || cls == fcc("cha ") || cls == fcc("cwor") || cls == fcc("cpar") || cls == fcc("citm"))
				return (long long) textSpans(this, v.str(), cls).size();
			break;
		case VT::Record:
			return (long long) v.rec->fields.size();
		case VT::Script:
			if (v.script->parent.type != VT::Script && v.script->parent.type != VT::Missing)
				return count(v.script->parent, cls, n);
			break;
		default:
			break;
	}
	failAt(n, -1708, sourceForm(v) + " doesn’t understand the “count” message.");
}

// ---- properties ----

Value Interpreter::getProperty(const Value& contIn, const RecordKey& key, const std::string& lname, const Node* n)
{
	Value cont = deref(contIn);
	FourCC code = key.code;
	auto cantGet = [&]() {
		std::string label = recordLabel(key);
		if (key.code == fcc("pcnt") || key.code == fcc("bgng") || key.code == fcc("end ")) label = n ? n->name : label;
		failAt(n, -1728, "Can’t get " + label + " of " + sourceForm(cont) + ".");
	};
	if (code == fcc("pcnt")) return cont;
	if (code == fcc("pcls")) {
		if (cont.type == VT::Record) {
			Value* f = cont.rec->find(key);
			if (f) return *f;
		}
		return Value::cls(classOf(cont));
	}
	switch (cont.type) {
		case VT::Record: {
			Value* f = cont.rec->find(key);
			if (f) return *f;
			if (code == fcc("leng")) return Value::integer((long long) cont.rec->fields.size());
			break;
		}
		case VT::List:
			if (code == fcc("leng")) return Value::integer((long long) cont.list->items.size());
			if (code == fcc("rest")) {
				if (cont.list->items.empty()) break;
				return Value::newList(std::vector<Value>(cont.list->items.begin() + 1, cont.list->items.end()));
			}
			if (code == fcc("rvse")) return Value::newList(std::vector<Value>(cont.list->items.rbegin(), cont.list->items.rend()));
			break;
		case VT::Text:
			if (code == fcc("leng")) return Value::integer((long long) characterSpans(cont.str()).size());
			if (code == fcc("ID  ")) {
				std::u32string u = utf8Decode(cont.str());
				if (u.size() == 1) return Value::integer(u[0]);
				Value l = Value::newList();
				for (char32_t c : u) l.list->items.push_back(Value::integer(c));
				return l;
			}
			if (code == fcc("strq")) return Value::text(shellQuote(cont.str()));
			if (code == fcc("psxp")) {
				const std::string& s = cont.str();
				if (!s.empty() && s[0] == '/') return cont;
				size_t colon = s.find(':');
				std::string vol = colon == std::string::npos ? s : s.substr(0, colon);
				std::string rest = colon == std::string::npos ? "" : s.substr(colon + 1);
				std::string out = vol == host_->bootVolumeName() ? "" : "/" + vol;
				out += "/";
				for (char c : rest) out += c == ':' ? '/' : c;
				return Value::text(out);
			}
			break;
		case VT::File: case VT::Alias:
			if (code == fcc("psxp")) return Value::text(cont.str());
			break;
		case VT::Date: {
			DateParts p = splitDate(*cont.d);
			switch (code) {
				case fcc("year"): return Value::integer(p.year);
				case fcc("mnth"): {
					static const char* const months[] = {"january", "february", "march", "april", "may", "june", "july",
						"august", "september", "october", "november", "december"};
					return Value::cls(termByName(months[p.month - 1])->code);
				}
				case fcc("day "): return Value::integer(p.day);
				case fcc("wkdy"): {
					static const char* const days[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};
					return Value::cls(termByName(days[p.weekday - 1])->code);
				}
				case fcc("hour"): return Value::integer(p.hours);
				case fcc("min "): return Value::integer(p.minutes);
				case fcc("scnd"): return Value::integer(p.seconds);
				case fcc("time"): return Value::integer(p.hours * 3600 + p.minutes * 60 + p.seconds);
				case fcc("dstr"): case fcc("tstr"): case fcc("shdt"): {
					std::string full = formatDate(*cont.d);
					size_t at = full.find(" at ");
					if (code == fcc("dstr")) return Value::text(full.substr(0, at));
					if (code == fcc("tstr")) return Value::text(at == std::string::npos ? "" : full.substr(at + 4));
					char buf[32];
					if (locale_.dateStyle == LocaleSettings::Europe)
						snprintf(buf, sizeof buf, "%02d.%02d.%02d", p.day, p.month, p.year % 100);
					else
						snprintf(buf, sizeof buf, "%d/%d/%02d", p.month, p.day, p.year % 100);
					return Value::text(buf);
				}
			}
			break;
		}
		case VT::Script: {
			ScriptP s = cont.script;
			if (s->isAppleScript) {
				switch (code) {
					case fcc("txdl"): return tid_;
					case fcc("vers"): return Value::text("2.8");
					case fcc("pnam"): return Value::text("AppleScript");
					case fcc("min "): return Value::integer(60);
					case fcc("hour"): return Value::integer(3600);
					case fcc("days"): return Value::integer(86400);
					case fcc("week"): return Value::integer(604800);
					default: break;
				}
				break;
			}
			if (!code) {
				BoxP b = findProperty(s, lname, true);
				if (b && b->defined) return b->v;
				ScriptP owner;
				HandlerDefP h = findHandler(s, lname, &owner);
				if (h) {
					Value v;
					v.type = VT::Handler;
					v.handler = std::make_shared<HandlerValue>();
					v.handler->def = h;
					v.handler->owner = owner;
					return v;
				}
				failAt(n, -1728, "Can’t get " + recordLabel(key) + ".");
			}
			if (code == fcc("pnam") && !s->name.empty()) return Value::text(s->name);
			if (code == fcc("pare")) return s->parent;
			// inherited
			if (s->parent.type != VT::Missing) {
				Value pv = s->parent;
				return getProperty(pv, key, lname, n);
			}
			break;
		}
		default:
			break;
	}
	cantGet();
}

void Interpreter::setProperty(const Value& contIn, const RecordKey& key, const std::string& lname, const Value& v, const Node* n)
{
	Value cont = deref(contIn);
	FourCC code = key.code;
	auto cantSet = [&]() {
		ScriptError e;
		e.number = -10006;
		e.message = Value::text("Can’t set " + recordLabel(key) + " of " + sourceForm(cont) + " to " + sourceForm(v) + ".");
		throw e;
	};
	(void) n;
	switch (cont.type) {
		case VT::Record: {
			Value* f = cont.rec->find(key);
			if (f) { *f = v; return; }
			break;
		}
		case VT::Script: {
			ScriptP s = cont.script;
			if (s->isAppleScript || code == fcc("txdl")) {
				if (code == fcc("txdl")) { tid_ = v; return; }
				break;
			}
			if (!code) {
				BoxP b = findProperty(s, lname, true);
				if (b) { b->v = v; b->defined = true; return; }
			}
			if (code == fcc("pare")) { s->parent = v; return; }
			break;
		}
		case VT::Date: {
			DateParts p = splitDate(*cont.d);
			long long y = p.year, m = p.month, d = p.day;
			long long t = p.hours * 3600 + p.minutes * 60 + p.seconds;
			Value nv = deref(v);
			switch (code) {
				case fcc("year"): y = toInteger(nv); break;
				case fcc("mnth"): {
					if (nv.type == VT::Class) {
						static const FourCC months[] = {fcc("jan "), fcc("feb "), fcc("mar "), fcc("apr "), fcc("may "), fcc("jun "),
							fcc("jul "), fcc("aug "), fcc("sep "), fcc("oct "), fcc("nov "), fcc("dec ")};
						m = 0;
						for (int k = 0; k < 12; k++)
							if (FourCC(nv.i) == months[k]) m = k + 1;
						if (!m) cantSet();
					} else {
						m = toInteger(nv);
					}
					break;
				}
				case fcc("day "): d = toInteger(nv); break;
				case fcc("hour"): t = toInteger(nv) * 3600 + p.minutes * 60 + p.seconds; break;
				case fcc("min "): t = p.hours * 3600 + toInteger(nv) * 60 + p.seconds; break;
				case fcc("scnd"): t = p.hours * 3600 + p.minutes * 60 + toInteger(nv); break;
				case fcc("time"): t = toInteger(nv); break;
				default: cantSet();
			}
			*cont.d = joinDate(y, m, d, t);
			return;
		}
		default:
			break;
	}
	cantSet();
}

} // namespace as
