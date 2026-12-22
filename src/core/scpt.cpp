// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reader for compiled script files and the decompiler that writes their source tree
// back as text.  See docs/SCPT.md for the layout; everything here was inferred from
// files osacompile wrote for scripts of our own.

#include "scpt.h"
#include "parser.h"
#include "runtime.h"
#include "text.h"
#include "value.h"

#include <cstring>

namespace as {

std::string formatDate(double secs);

namespace {

const char kMagic[] = "FasdUAS ";
const uint32_t kTrailerMagic = 0xfadedead;

uint16_t be16(const std::string& b, size_t o)
{
	return uint16_t((uint8_t(b[o]) << 8) | uint8_t(b[o + 1]));
}

uint32_t be32(const std::string& b, size_t o)
{
	return (uint32_t(be16(b, o)) << 16) | be16(b, o + 2);
}

[[noreturn]] void bad(const std::string& why)
{
	throw ScptError{"Not a compiled script this reader understands: " + why + "."};
}

} // namespace

bool isCompiledScript(const std::string& bytes)
{
	return bytes.size() >= 16 && bytes.compare(0, 8, kMagic) == 0;
}

ScptFile::ScptFile(const std::string& b)
{
	if (!isCompiledScript(b)) bad("no FasdUAS header");
	if (b.size() < 16 + 12) bad("file too short");
	version_ = b.substr(8, 8);
	// trailer: "ascr", a 32-bit word, 0xfadedead
	size_t end = b.size() - 12;
	if (b.compare(end, 4, "ascr") != 0 || be32(b, b.size() - 4) != kTrailerMagic) bad("no trailer");
	size_t o = 16;
	auto need = [&](size_t n) { if (o + n > end) bad("truncated record"); };
	while (o < end) {
		uint8_t tag = uint8_t(b[o]);
		if (tag == 0 && o + 1 == end) break; // padding to an even length
		need(5);
		ScptObject ob;
		ob.tag = tag;
		ob.id = int16_t(be16(b, o + 1));
		uint16_t n = be16(b, o + 3);
		auto readRefs = [&](size_t at, size_t count) {
			if (at + 2 * count > end) bad("truncated reference list");
			for (size_t k = 0; k < count; k++) ob.refs.push_back(int16_t(be16(b, at + 2 * k)));
		};
		switch (tag) {
			case 0x01: case 0x03:
				ob.value = n;
				o += 5;
				break;
			case 0x02: case 0x06: case 0x10:
				readRefs(o + 5, n);
				o += 5 + 2 * size_t(n);
				break;
			case 0x0e:
				need(6);
				ob.kind = uint8_t(b[o + 5]);
				readRefs(o + 6, n);
				o += 6 + 2 * size_t(n);
				break;
			case 0x0d:
				need(12);
				ob.kind = uint8_t(b[o + 5]);
				ob.flags = be16(b, o + 6);
				ob.from = be16(b, o + 8);
				ob.to = be16(b, o + 10);
				readRefs(o + 12, n);
				o += 12 + 2 * size_t(n);
				break;
			case 0x07: case 0x08: case 0x0c: case 0x11:
				need(5 + size_t(n));
				ob.data = b.substr(o + 5, n);
				o += 5 + size_t(n);
				break;
			case 0x0a: case 0x0b: case 0x0f:
				need(6 + size_t(n));
				ob.kind = uint8_t(b[o + 5]);
				ob.data = b.substr(o + 6, n);
				o += 6 + size_t(n);
				break;
			default: {
				char buf[64];
				snprintf(buf, sizeof buf, "unknown record type 0x%02x at offset %zu", tag, o);
				bad(buf);
			}
		}
		objects_[ob.id] = std::move(ob);
	}
	if (!objects_.count(0)) bad("no root object");
}

const ScptObject& ScptFile::object(int16_t id) const
{
	auto it = objects_.find(id);
	if (it == objects_.end()) bad("reference to a missing object");
	return it->second;
}

// ---- decompiler ----

namespace {

FourCC fourCC(const std::string& s, size_t o = 0)
{
	if (s.size() < o + 4) return 0;
	return (FourCC(uint8_t(s[o])) << 24) | (FourCC(uint8_t(s[o + 1])) << 16) | (FourCC(uint8_t(s[o + 2])) << 8) | uint8_t(s[o + 3]);
}


// Terms as the decompiler spells them, where they differ from the runtime's names.
const struct { const char* code; const char* name; } kDecompTerms[] = {
	{"ascr", "AppleScript"}, {"psxf", "POSIX file"}, {"psxp", "POSIX path"}, {"ret ", "return"},
	{"lnfd", "linefeed"}, {"tab ", "tab"}, {"spac", "space"}, {"quot", "quote"}, {"pi  ", "pi"},
	{"rslt", "result"}, {"pare", "parent"}, {"txdl", "text item delimiters"}, {"osax", "scripting addition"},
	{"strq", "quoted form"}, {"shdt", "short date string"}, {"tstr", "time string"}, {"dstr", "date string"},
	{"utxt", "Unicode text"}, {"TEXT", "string"}, {"ID  ", "id"}, {"leng", "length"}, {"rest", "rest"},
	{"rvse", "reverse"}, {"pcnt", "contents"}, {"days", "days"}, {"week", "weeks"}, {"hour", "hours"},
	{"min ", "minutes"}, {"scnd", "seconds"}, {"year", "year"}, {"mnth", "month"}, {"day ", "day"},
	{"wkdy", "weekday"}, {"time", "time"}, {"nmbr", "number"}, {"pnam", "name"}, {"pcls", "class"},
	{"vers", "version"}, {"msng", "missing value"},
	{nullptr, nullptr},
};

const struct { const char* code; const char* plural; } kPlurals[] = {
	{"cobj", "items"}, {"cha ", "characters"}, {"cwor", "words"}, {"cpar", "paragraphs"},
	{"citm", "text items"}, {"ctxt", "text"}, {nullptr, nullptr},
};

// Enumerated values: type code + value code.
const struct { const char* code; const char* name; } kEnums[] = {
	{"boovtrue", "true"}, {"boovfals", "false"}, {"savoyes ", "yes"}, {"savono  ", "no"}, {"savoask ", "ask"},
	{"olierndU", "up"}, {"olierndD", "down"}, {"olierndN", "to nearest"}, {"olierndZ", "toward zero"},
	{"olierndS", "as taught in school"}, {"conscase", "case"}, {"consdiac", "diacriticals"},
	{"conswhit", "white space"}, {"conshyph", "hyphens"}, {"conspunc", "punctuation"},
	{"consnume", "numeric strings"}, {"consexpa", "expansion"}, {"consrmte", "application responses"},
	{nullptr, nullptr},
};

struct LabelDef { const char* code; const char* name; bool boolean; };
struct EventDef { const char* code; const char* name; LabelDef labels[5]; };
const EventDef kEvents[] = {
	{"ascrerr ", "error", {{"errn", "number", false}, {"erob", "from", false}, {"ptlr", "partial result", false}, {"errt", "to", false}}},
	{"misccurd", "current date", {}},
	{"corecnte", "count", {{"kocl", "each", false}}},
	{"sysoexec", "do shell script", {{"alen", "altering line endings", true}, {"badm", "administrator privileges", true},
		{"RApw", "password", false}, {"RUsr", "user name", false}}},
	{"sysorond", "round", {{"dire", "rounding", false}}},
	{"sysooffs", "offset", {{"psof", "of", false}, {"psin", "in", false}}},
	{"sysorand", "random number", {{"from", "from", false}, {"to  ", "to", false}, {"seed", "with seed", false}}},
	{"ascrcmnt", "log", {}},
	{"aevtoapp", "run", {}},
	{"sysocton", "ASCII number", {}},
	{"sysontoc", "ASCII character", {}},
	{"sysoGMT ", "time to GMT", {}},
	{nullptr, nullptr, {}},
};

const char* const kOrdinals[] = {"first", "second", "third", "fourth", "fifth", "sixth", "seventh", "eighth", "ninth", "tenth"};

std::string utf16be(const std::string& d)
{
	std::u32string u;
	for (size_t k = 0; k + 1 < d.size(); k += 2) {
		char32_t c = be16(d, k);
		if (c >= 0xD800 && c < 0xDC00 && k + 3 < d.size()) {
			char32_t lo = be16(d, k + 2);
			if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); k += 2; }
		}
		u += c;
	}
	return utf8Encode(u);
}

std::string percentDecode(const std::string& s)
{
	std::string out;
	for (size_t k = 0; k < s.size(); k++) {
		if (s[k] == '%' && k + 2 < s.size() && isxdigit((unsigned char) s[k + 1]) && isxdigit((unsigned char) s[k + 2])) {
			out += char(std::stoi(s.substr(k + 1, 2), nullptr, 16));
			k += 2;
		} else {
			out += s[k];
		}
	}
	return out;
}

class Decompiler {
public:
	explicit Decompiler(const ScptFile& f) : f_(f) {}

	std::string run()
	{
		const ScptObject& root = f_.object(0);
		if (root.refs.size() < 2) bad("root object without a source tree");
		std::vector<std::string> lines;
		stmts(root.refs[1], 0, lines);
		std::string out;
		for (auto& l : lines) out += l + "\n";
		return out;
	}

private:
	const ScptFile& f_;

	const ScptObject& O(int16_t id) const { return f_.object(id); }
	bool isNil(int16_t id) const { const ScptObject& o = O(id); return o.tag == 0x01 || (o.tag == 0x02 && o.refs.empty()) || (o.tag == 0x06 && o.refs.empty()); }
	int kindOf(int16_t id) const { const ScptObject& o = O(id); return o.tag == 0x0d ? o.kind : -1; }
	int16_t kid(const ScptObject& o, size_t k) const
	{
		if (k >= o.refs.size()) bad("node with too few parts");
		return o.refs[k];
	}

	// a list made of pairs (02: item, rest)
	std::vector<int16_t> cons(int16_t id) const
	{
		std::vector<int16_t> out;
		for (int guard = 0; guard < 100000; guard++) {
			const ScptObject& o = O(id);
			if (o.tag != 0x02 || o.refs.size() < 2) break;
			out.push_back(o.refs[0]);
			id = o.refs[1];
		}
		return out;
	}

	// a list of labeled parts (06: label, value, rest)
	std::vector<std::pair<int16_t, int16_t>> labeled(int16_t id) const
	{
		std::vector<std::pair<int16_t, int16_t>> out;
		for (int guard = 0; guard < 100000; guard++) {
			const ScptObject& o = O(id);
			if (o.tag != 0x06 || o.refs.size() < 3) break;
			out.push_back({o.refs[0], o.refs[1]});
			id = o.refs[2];
		}
		return out;
	}

	static bool plainIdentifier(const std::string& s)
	{
		if (s.empty()) return false;
		for (size_t k = 0; k < s.size(); k++) {
			unsigned char c = s[k];
			if (!(isalpha(c) || c == '_' || (k && isdigit(c)))) return false;
		}
		return !isReservedWord(s);
	}

	std::string identName(int16_t id) const
	{
		const ScptObject& o = O(id);
		if (o.tag == 0x0b && o.kind == 0x30 && o.data.size() >= 2) {
			size_t n = be16(o.data, 0);
			std::string lowerName = o.data.substr(2, n);
			std::string display;
			if (o.data.size() >= 4 + n) {
				size_t m = be16(o.data, 2 + n);
				display = o.data.substr(4 + n, m);
			}
			return display.empty() ? lowerName : display;
		}
		if (o.tag == 0x0a) return termName(id);
		if (o.tag == 0x0e && o.kind == 0xb1) return textOf(id);
		bad("unexpected identifier record");
	}

	std::string ident(int16_t id) const
	{
		const ScptObject& o = O(id);
		if (o.tag == 0x0a) return termName(id);
		std::string s = identName(id);
		return plainIdentifier(s) ? s : "|" + s + "|";
	}

	std::string textOf(int16_t id) const
	{
		const ScptObject& o = O(id);
		if (o.refs.empty()) return "";
		return utf16be(O(o.refs[0]).data);
	}

	static std::string nameOfCode(FourCC c)
	{
		std::string s = fourCCString(c);
		for (auto* t = kDecompTerms; t->code; t++)
			if (s == t->code) return t->name;
		if (const Term* t = termByCode(c)) return t->name;
		if (const char* p = propertyName(c)) return p;
		return "«class " + s + "»";
	}

	std::string termName(int16_t id) const
	{
		const ScptObject& o = O(id);
		if (o.kind == 0x0b) return enumName(o.data);
		return nameOfCode(fourCC(o.data));
	}

	static std::string enumName(const std::string& d)
	{
		std::string s = d.substr(0, 8);
		for (auto* e = kEnums; e->code; e++)
			if (s == e->code) return e->name;
		FourCC v = fourCC(d, 4);
		if (const Term* t = termByCode(v)) return t->name;
		return "«constant ****" + fourCCString(v) + "»";
	}

	std::string plural(int16_t clsId) const
	{
		std::string c = O(clsId).data.substr(0, 4);
		for (auto* p = kPlurals; p->code; p++)
			if (c == p->code) return p->plural;
		return nameOfCode(fourCC(c)) + "s";
	}

	static std::string quote(const std::string& s)
	{
		std::string out = "\"";
		for (char c : s) {
			if (c == '"' || c == '\\') out += '\\';
			out += c;
		}
		return out + "\"";
	}

	std::string literal(int16_t id) const
	{
		const ScptObject& o = O(id);
		switch (o.tag) {
			case 0x01: return "";
			case 0x03: return std::to_string(int16_t(o.value));
			case 0x07: return std::to_string(int32_t(be32(o.data, 0)));
			case 0x08: {
				uint64_t bits = (uint64_t(be32(o.data, 0)) << 32) | be32(o.data, 4);
				double d;
				memcpy(&d, &bits, sizeof d);
				return formatReal(d);
			}
			case 0x0a: return termName(id);
			case 0x0b:
				if (o.kind == 0x30) return ident(id);
				return enumName(o.data);
			case 0x0e:
				if (o.kind == 0xb1) return quote(textOf(id));
				if (o.kind == 0x15 && o.refs.size() >= 2) return literal(o.refs[1]) + " of " + literal(o.refs[0]);
				break;
			case 0x0f:
				return descriptor(o.data);
			case 0x0d:
				return expr(id);
		}
		char buf[48];
		snprintf(buf, sizeof buf, "«data record %02x»", o.tag);
		return buf;
	}

	std::string descriptor(const std::string& d) const
	{
		FourCC type = fourCC(d);
		std::string body = d.substr(4);
		if (type == fcc("ldt ") && body.size() == 8) {
			int64_t secs = int64_t((uint64_t(be32(body, 0)) << 32) | be32(body, 4));
			return "date " + quote(formatDate(double(secs)));
		}
		if (type == fcc("furl")) {
			std::string url = body;
			if (url.compare(0, 7, "file://") == 0) url = url.substr(7);
			std::string path = percentDecode(url);
			if (path.size() > 1 && path.back() == '/') path.pop_back();
			return "file " + quote(posixToHFS(path));
		}
		static const char* hex = "0123456789ABCDEF";
		std::string out = "«data " + fourCCString(type);
		for (unsigned char c : body) { out += hex[c >> 4]; out += hex[c & 15]; }
		return out + "»";
	}

	// ---- expressions ----

	static const char* comparison(int kind, unsigned flags)
	{
		unsigned v = flags & 0x1ff;
		switch (kind) {
			case 0x3d: return v == 1 ? "is equal to" : v == 2 ? "equals" : v == 3 ? "is" : "=";
			case 0x3e: return v == 1 ? "is not equal to" : v == 256 ? "is not" : "≠";
			case 0x3f: return v == 1 ? "is greater than" : v == 256 ? "is not less than or equal to" : v == 257 ? "comes after" : ">";
			case 0x40: return v == 1 ? "is greater than or equal to" : v == 256 ? "is not less than" : v == 257 ? "does not come before" : "≥";
			case 0x41: return v == 1 ? "is less than" : v == 256 ? "is not greater than or equal to" : v == 257 ? "comes before" : "<";
			case 0x42: return v == 1 ? "is less than or equal to" : v == 256 ? "is not greater than" : v == 257 ? "does not come after" : "≤";
			case 0x43: return v == 256 ? "begins with" : "starts with";
			case 0x44: return "ends with";
		}
		return nullptr;
	}

	static const char* arithmetic(int kind)
	{
		switch (kind) {
			case 0x46: return "and";
			case 0x47: return "or";
			case 0x5b: return "+";
			case 0x5c: return "-";
			case 0x5d: return "*";
			case 0x5e: return "/";
			case 0x5f: return "div";
			case 0x60: return "mod";
			case 0x61: return "^";
			case 0x62: return "&";
			case 0x63: return "as";
		}
		return nullptr;
	}

	std::string spec(const ScptObject& o) const
	{
		unsigned fl = o.flags;
		switch (o.kind) {
			case 0x32: return (fl & 1) ? plural(kid(o, 0)) : "every " + literal(kid(o, 0));
			case 0x33: return "some " + literal(kid(o, 0));
			case 0x3c: return "middle " + literal(kid(o, 0));
			case 0x38: return literal(kid(o, 0)) + " before";
			case 0x39: return literal(kid(o, 0)) + " after";
			case 0x3a: return "beginning";
			case 0x3b: return "end";
			case 0x34: {
				std::string cls = literal(kid(o, 0));
				const ScptObject& ix = O(kid(o, 1));
				int index = 0;
				bool known = false;
				if (ix.tag == 0x0d && ix.kind == 0x6d && !ix.refs.empty() && O(ix.refs[0]).tag == 0x03) {
					index = int16_t(O(ix.refs[0]).value);
					known = true;
				}
				if ((fl & 0x1ff) == 256) return "front " + cls;
				if ((fl & 0x1ff) == 257) return "back " + cls;
				if ((fl & 1) && known) {
					if (index == -1) return "last " + cls;
					if (index >= 1 && index <= 10) return std::string(kOrdinals[index - 1]) + " " + cls;
				}
				return cls + " " + expr(kid(o, 1));
			}
			case 0x35: {
				std::string form = O(kid(o, 2)).data;
				std::string cls = literal(kid(o, 0));
				if (form.size() >= 8 && form.compare(4, 4, "ID  ") == 0) return cls + " id " + expr(kid(o, 1));
				return cls + " " + expr(kid(o, 1));
			}
			case 0x37: {
				unsigned v = fl & 0x1ff;
				if (v == 0)
					return literal(kid(o, 0)) + " from " + expr(kid(o, 1)) + " to " + expr(kid(o, 2));
				std::string c = O(kid(o, 0)).data.substr(0, 4);
				std::string name = c == "ctxt" ? "text" : plural(kid(o, 0));
				return name + " " + expr(kid(o, 1)) + (v == 257 ? " through " : " thru ") + expr(kid(o, 2));
			}
		}
		return "";
	}

	std::string expr(int16_t id) const
	{
		const ScptObject& o = O(id);
		if (o.tag != 0x0d) return literal(id);
		unsigned fl = o.flags;
		int k = o.kind;
		switch (k) {
			case 0x6d: return literal(kid(o, 0));
			case 0x6f: return ident(kid(o, 0));
			case 0x6c:
				if ((fl & 0xff) == 5) return "(" + expr(kid(o, 0)) + ")";
				if (fl & 256) return "the " + expr(kid(o, 0));
				return expr(kid(o, 0));
			case 0x31: return literal(kid(o, 0));
			case 0x45:
				if (fl & 1) return binary(o, kid(o, 1), "is in", kid(o, 0));
				return binary(o, kid(o, 0), "contains", kid(o, 1));
			case 0x48: {
				const ScptObject& x = O(kid(o, 0));
				if (x.tag == 0x0d && x.kind == 0x45) {
					if (x.flags & 1) return binary(x, kid(x, 1), "is not in", kid(x, 0));
					return binary(x, kid(x, 0), "does not contain", kid(x, 1));
				}
				if (x.tag == 0x0d && x.kind == 0x43)
					return binary(x, kid(x, 0), (x.flags & 256) ? "does not begin with" : "does not start with", kid(x, 1));
				if (x.tag == 0x0d && x.kind == 0x44)
					return binary(x, kid(x, 0), "does not end with", kid(x, 1));
				if (x.tag == 0x0d && x.kind == 0x48)
					return "not (" + expr(kid(o, 0)) + ")";
				return "not " + expr(kid(o, 0));
			}
			case 0x64: return "-" + expr(kid(o, 0));
			case 0x4a: {
				std::string out = "{";
				bool first = true;
				for (int16_t c : cons(kid(o, 0))) {
					if (!first) out += ", ";
					first = false;
					out += expr(c);
				}
				return out + "}";
			}
			case 0x4b: {
				std::string out = "{";
				bool first = true;
				for (auto& p : labeled(kid(o, 0))) {
					if (!first) out += ", ";
					first = false;
					out += ident(p.first) + ":" + expr(p.second);
				}
				return out + "}";
			}
			case 0x6e: {
				unsigned v = fl & 0xff;
				std::string what = expr(kid(o, 0));
				if (v == 1) return "my " + what;
				if (v == 2) return "its " + what;
				if (v == 3) return expr(kid(o, 1)) + "'s " + what;
				int sk = kindOf(kid(o, 0));
				if (sk == 0x38 || sk == 0x39) return what + " " + expr(kid(o, 1));
				return what + ((fl & 256) ? " in " : " of ") + expr(kid(o, 1));
			}
			case 0x32: case 0x33: case 0x34: case 0x35: case 0x37: case 0x38: case 0x39:
			case 0x3a: case 0x3b: case 0x3c:
				return spec(o);
			case 0x36: return expr(kid(o, 0)) + ((fl & 0xff) == 1 ? " where " : " whose ") + expr(kid(o, 1));
			case 0x66: return "me";
			case 0x67: return "it";
			case 0x65: return "get " + expr(kid(o, 0));
			case 0x4e: return "a reference to " + expr(kid(o, 0));
			case 0x49: return call(o);
			case 0x4c: return isNil(kid(o, 0)) ? "return" : "return " + expr(kid(o, 0));
			case 0x4d: return "continue " + expr(kid(o, 0));
			case 0x53: return "exit repeat";
			case 0x72: return "set " + expr(kid(o, 1)) + " to " + expr(kid(o, 0));
			case 0x73: return "copy " + expr(kid(o, 0)) + " to " + expr(kid(o, 1));
			case 0x52: return errorStatement(o, "error");
		}
		if (const char* c = comparison(k, fl))
			return binary(o, kid(o, 0), c, kid(o, 1));
		if (const char* a = arithmetic(k))
			return binary(o, kid(o, 0), a, kid(o, 1));
		char buf[48];
		snprintf(buf, sizeof buf, "«node %02x»", k);
		return buf;
	}

	// How loosely an expression binds, for setting off operands in parentheses; 0 for
	// expressions that never need them.  The values follow the operator precedence,
	// with references ("x of y") between "+" and "&" and handler calls between "*"
	// and "+", which is where the decompiler was seen to add parentheses.
	int looseness(int16_t id) const
	{
		switch (kindOf(id)) {
			case 0x61: return 6;
			case 0x5d: case 0x5e: case 0x5f: case 0x60: return 8;
			case 0x49: return 9;
			case 0x5b: case 0x5c: return 10;
			case 0x6e: return 11;
			case 0x62: return 12;
			case 0x43: case 0x44: case 0x45: return 13;
			case 0x63: return 14;
			case 0x3f: case 0x40: case 0x41: case 0x42: return 16;
			case 0x3d: case 0x3e: return 18;
			case 0x48: return 20;
			case 0x46: return 22;
			case 0x47: return 24;
		}
		return 0;
	}

	std::string operand(int16_t id, int op, bool right) const
	{
		int l = looseness(id);
		if (l && (right ? l >= op : l > op)) return "(" + expr(id) + ")";
		return expr(id);
	}

	std::string binary(const ScptObject& o, int16_t left, const char* word, int16_t right) const
	{
		int op = looseness(o.id);
		std::string r = operand(right, op, true);
		// the decompiler always sets off a power on the right
		if (kindOf(right) == 0x61 && r[0] != '(') r = "(" + r + ")";
		return operand(left, op, false) + " " + word + " " + r;
	}

	const EventDef* eventOf(const ScptObject& name) const
	{
		if (name.tag != 0x0a || name.kind != 0x2e || name.data.size() < 8) return nullptr;
		for (auto* e = kEvents; e->code; e++)
			if (name.data.compare(0, 8, e->code) == 0) return e;
		return nullptr;
	}

	std::string labelName(const EventDef* ev, int16_t labelId, bool* boolean) const
	{
		*boolean = false;
		const ScptObject& l = O(labelId);
		if (l.tag == 0x0a && ev) {
			for (const LabelDef& d : ev->labels) {
				if (d.code && l.data.compare(0, 4, d.code) == 0) {
					*boolean = d.boolean;
					return d.name;
				}
			}
		}
		if (l.tag == 0x0a) return nameOfCode(fourCC(l.data));
		return ident(labelId);
	}

	bool booleanValue(int16_t id, bool* value) const
	{
		const ScptObject& v = O(id);
		if (v.tag == 0x0d && v.kind == 0x6d && !v.refs.empty())
			return booleanValue(v.refs[0], value);
		{
			const ScptObject& x = v;
			if ((x.tag == 0x0a || x.tag == 0x0b) && x.kind == 0x0b && x.data.size() >= 8 && x.data.compare(0, 4, "boov") == 0) {
				*value = x.data.compare(4, 4, "true") == 0;
				return true;
			}
		}
		return false;
	}

	std::string labeledArgs(const EventDef* ev, int16_t listId, bool userHandler) const
	{
		std::string out;
		std::vector<std::string> withs, withouts, given;
		for (auto& p : labeled(listId)) {
			bool isBool = false;
			std::string name = labelName(ev, p.first, &isBool);
			const ScptObject& l = O(p.first);
			bool userLabel = l.tag != 0x0a || (userHandler && !preposition(l.data));
			bool b;
			if ((isBool || userLabel) && booleanValue(p.second, &b)) {
				(b ? withs : withouts).push_back(name);
				continue;
			}
			if (userLabel && userHandler) {
				given.push_back(name + ":" + expr(p.second));
				continue;
			}
			if (l.tag == 0x0a && userHandler && !ev) {
				const char* prep = preposition(l.data);
				if (prep) { out += std::string(" ") + prep + " " + expr(p.second); continue; }
				given.push_back(name + ":" + expr(p.second));
				continue;
			}
			out += " " + name + " " + expr(p.second);
		}
		if (!given.empty()) {
			out += " given ";
			for (size_t k = 0; k < given.size(); k++) out += (k ? ", " : "") + given[k];
		}
		auto joinAnd = [](const std::vector<std::string>& v) {
			std::string s;
			for (size_t k = 0; k < v.size(); k++) s += (k == 0 ? "" : k + 1 == v.size() ? " and " : ", ") + v[k];
			return s;
		};
		if (!withs.empty()) out += " with " + joinAnd(withs);
		if (!withouts.empty()) out += " without " + joinAnd(withouts);
		return out;
	}

	static const char* preposition(const std::string& code)
	{
		static const char* const preps[] = {"at  ", "by  ", "thru", "from", "on  ", "to  ", "into", "onto", "over", "for ", nullptr};
		static const char* const names[] = {"at", "by", "thru", "from", "on", "to", "into", "onto", "over", "for"};
		for (int k = 0; preps[k]; k++)
			if (code.compare(0, 4, preps[k]) == 0) return names[k];
		return nullptr;
	}

	std::string call(const ScptObject& o) const
	{
		const ScptObject& name = O(kid(o, 0));
		unsigned v = o.flags & 0xff;
		if (name.tag == 0x0b) {
			std::string n = ident(kid(o, 0));
			int16_t args = kid(o, 1);
			bool labeledCall = v == 1 || (o.refs.size() > 2 && !labeled(o.refs[2]).empty());
			if (!labeledCall) {
				std::string out = n + "(";
				bool first = true;
				for (int16_t a : cons(args)) {
					if (!first) out += ", ";
					first = false;
					out += expr(a);
				}
				return out + ")";
			}
			std::string out = n;
			const ScptObject& a = O(args);
			if (!isNil(args) && a.tag == 0x0d) out += " of " + expr(args);
			if (o.refs.size() > 2) out += labeledArgs(nullptr, o.refs[2], true);
			return out;
		}
		const EventDef* ev = eventOf(name);
		std::string out;
		if (ev) out = ev->name;
		else if (name.tag == 0x0a && name.data.size() >= 8) out = "«event " + name.data.substr(0, 8) + "»";
		else out = "«event ????????»";
		if (o.refs.size() > 1 && !isNil(o.refs[1]))
			out += (v == 1 ? " of " : " ") + expr(o.refs[1]);
		if (o.refs.size() > 2) out += labeledArgs(ev, o.refs[2], false);
		return out;
	}

	std::string errorStatement(const ScptObject& o, const std::string& word) const
	{
		static const EventDef& errorEvent = kEvents[0];
		std::string out = word;
		if (o.refs.size() > 1 && !isNil(o.refs[1])) out += " " + expr(o.refs[1]);
		if (o.refs.size() > 2) out += labeledArgs(&errorEvent, o.refs[2], false);
		return out;
	}

	std::string signature(const ScptObject& sig) const
	{
		const ScptObject& name = O(kid(sig, 0));
		if (name.tag != 0x0b) {
			const EventDef* ev = eventOf(name);
			std::string out = ev ? ev->name : "«event " + name.data.substr(0, 8) + "»";
			if (sig.refs.size() > 1 && !isNil(sig.refs[1])) out += " " + expr(sig.refs[1]);
			return out;
		}
		std::string n = ident(kid(sig, 0));
		int16_t params = kid(sig, 1);
		bool labeledDef = O(params).tag == 0x0d || (sig.refs.size() > 2 && !labeled(sig.refs[2]).empty());
		if (!labeledDef) {
			std::string out = n + "(";
			bool first = true;
			for (int16_t p : cons(params)) {
				if (!first) out += ", ";
				first = false;
				out += expr(p);
			}
			return out + ")";
		}
		std::string out = n;
		if (O(params).tag == 0x0d) out += " of " + expr(params);
		std::vector<std::string> given;
		if (sig.refs.size() > 2) {
			for (auto& p : labeled(sig.refs[2])) {
				const ScptObject& l = O(p.first);
				const char* prep = l.tag == 0x0a ? preposition(l.data) : nullptr;
				if (prep) out += std::string(" ") + prep + " " + expr(p.second);
				else given.push_back(ident(p.first) + ":" + expr(p.second));
			}
		}
		if (!given.empty()) {
			out += " given ";
			for (size_t k = 0; k < given.size(); k++) out += (k ? ", " : "") + given[k];
		}
		return out;
	}

	// ---- statements ----

	void stmts(int16_t id, int ind, std::vector<std::string>& out) const
	{
		if (isNil(id)) return;
		const ScptObject& o = O(id);
		if (o.tag == 0x0d && o.kind == 0x6b) {
			for (int16_t c : cons(kid(o, 0))) stmt(c, ind, out);
			return;
		}
		stmt(id, ind, out);
	}

	void block(const std::string& head, int16_t body, const std::string& tail, int ind, std::vector<std::string>& out) const
	{
		std::string t(ind, '\t');
		out.push_back(t + head);
		stmts(body, ind + 1, out);
		out.push_back(t + tail);
	}

	std::string comment(const ScptObject& line) const
	{
		if (line.refs.size() < 3 || isNil(line.refs[2])) return "";
		std::string text = textOf(line.refs[2]);
		return ((line.flags & 0xff) == 6 ? "#" : "--") + text;
	}

	void stmt(int16_t id, int ind, std::vector<std::string>& out) const
	{
		if (isNil(id)) return;
		const ScptObject& o = O(id);
		std::string t(ind, '\t');
		if (o.tag != 0x0d) { out.push_back(t + literal(id)); return; }
		unsigned fl = o.flags;
		switch (o.kind) {
			case 0x6c: {
				unsigned v = fl & 0xff;
				if (v == 5 || (fl & 256)) break; // parenthesised expression or "the"
				std::string c = comment(o);
				if (isNil(kid(o, 0))) { out.push_back(c.empty() ? "" : t + c); return; }
				size_t at = out.size();
				stmt(kid(o, 0), ind, out);
				if (!c.empty() && out.size() > at) out[at] += " " + c;
				return;
			}
			case 0x5a: {
				std::string cond = expr(kid(o, 0));
				if (fl & 1) {
					out.push_back(t + "if " + cond + " then " + inlineStmt(kid(o, 1)));
					return;
				}
				out.push_back(t + "if " + cond + " then");
				stmts(kid(o, 1), ind + 1, out);
				std::vector<int16_t> elseIfs = cons(kid(o, 2));
				for (size_t e = 0; e + 1 < elseIfs.size(); e += 2) {
					out.push_back(t + "else if " + expr(elseIfs[e]) + " then");
					stmts(elseIfs[e + 1], ind + 1, out);
				}
				if (o.refs.size() > 3 && !isNil(o.refs[3])) {
					out.push_back(t + "else");
					stmts(o.refs[3], ind + 1, out);
				}
				out.push_back(t + "end if");
				return;
			}
			case 0x54: block("repeat", kid(o, 0), "end repeat", ind, out); return;
			case 0x55: block("repeat " + expr(kid(o, 1)) + " times", kid(o, 0), "end repeat", ind, out); return;
			case 0x56: block("repeat while " + expr(kid(o, 1)), kid(o, 0), "end repeat", ind, out); return;
			case 0x57: block("repeat until " + expr(kid(o, 1)), kid(o, 0), "end repeat", ind, out); return;
			case 0x58: block("repeat with " + ident(kid(o, 1)) + " in " + expr(kid(o, 2)), kid(o, 0), "end repeat", ind, out); return;
			case 0x59: {
				std::string h = "repeat with " + ident(kid(o, 1)) + " from " + expr(kid(o, 2)) + " to " + expr(kid(o, 3));
				if (o.refs.size() > 4 && !isNil(o.refs[4])) h += " by " + expr(o.refs[4]);
				block(h, kid(o, 0), "end repeat", ind, out);
				return;
			}
			case 0x4f:
				if (fl & 1) { out.push_back(t + "tell " + expr(kid(o, 1)) + " to " + inlineStmt(kid(o, 0))); return; }
				block("tell " + expr(kid(o, 1)), kid(o, 0), "end tell", ind, out);
				return;
			case 0x51: {
				out.push_back(t + "try");
				stmts(kid(o, 0), ind + 1, out);
				const ScptObject& pat = O(kid(o, 1));
				bool hasVars = pat.refs.size() > 1 && (!isNil(pat.refs[1]) || (pat.refs.size() > 2 && !labeled(pat.refs[2]).empty()));
				int16_t handler = o.refs.size() > 2 ? o.refs[2] : -32768;
				if (hasVars || (handler != -32768 && !isNil(handler))) {
					out.push_back(t + errorStatement(pat, "on error"));
					if (handler != -32768) stmts(handler, ind + 1, out);
				}
				out.push_back(t + "end try");
				return;
			}
			case 0x69: {
				const ScptObject& sig = O(kid(o, 0));
				std::string name = O(kid(sig, 0)).tag == 0x0b ? ident(kid(sig, 0)) : signature(sig);
				block(std::string((fl & 256) ? "to " : "on ") + signature(sig), kid(o, 1), "end " + name, ind, out);
				return;
			}
			case 0x68: {
				std::string name = isNil(kid(o, 0)) ? "" : ident(kid(o, 0));
				block(name.empty() ? "script" : "script " + name, kid(o, 1), "end script", ind, out);
				return;
			}
			case 0x6a:
				out.push_back(t + "property " + ident(kid(o, 0)) + " : " + expr(kid(o, 1)));
				return;
			case 0x70: case 0x71: {
				std::string s = o.kind == 0x70 ? "global " : "local ";
				bool first = true;
				for (int16_t c : cons(kid(o, 0))) {
					if (!first) s += ", ";
					first = false;
					s += ident(c);
				}
				out.push_back(t + s);
				return;
			}
			case 0x50: {
				auto attrs = [&](int16_t list) {
					std::vector<int16_t> v = cons(list);
					std::string s;
					for (size_t k = 0; k < v.size(); k++)
						s += (k == 0 ? "" : k + 1 == v.size() ? " and " : ", ") + literal(v[k]);
					return s;
				};
				std::string cons_ = attrs(kid(o, 1)), ign = attrs(kid(o, 2));
				std::string head, tail;
				if (!cons_.empty()) {
					head = "considering " + cons_ + (ign.empty() ? "" : " but ignoring " + ign);
					tail = "end considering";
				} else {
					head = "ignoring " + ign;
					tail = "end ignoring";
				}
				block(head, kid(o, 0), tail, ind, out);
				return;
			}
			case 0x74:
				block("with timeout of " + expr(kid(o, 1)) + " seconds", kid(o, 0), "end timeout", ind, out);
				return;
			case 0x75: {
				std::string h = "with transaction";
				if (o.refs.size() > 1 && !isNil(o.refs[1])) h += " " + expr(o.refs[1]);
				block(h, kid(o, 0), "end transaction", ind, out);
				return;
			}
			case 0x77:
				block("using terms from " + expr(kid(o, 1)), kid(o, 0), "end using terms from", ind, out);
				return;
			case 0x6b:
				stmts(id, ind, out);
				return;
		}
		out.push_back(t + expr(id));
	}

	std::string inlineStmt(int16_t id) const
	{
		std::vector<std::string> lines;
		stmt(id, 0, lines);
		std::string s;
		for (auto& l : lines) s += (s.empty() ? "" : " ") + l;
		return s;
	}
};

} // namespace

std::string decompileScript(const std::string& bytes)
{
	ScptFile f(bytes);
	return Decompiler(f).run();
}

// ---- persistent state ----

namespace {

// Reads the script state: object 0's fourth part is a vector of the enclosing
// script's state, a vector of names, and then one value per name (docs/SCPT.md,
// "Script state").  Values that occur under several names are one object in the
// file, so the reader keeps them shared.
class StateReader {
public:
	explicit StateReader(const ScptFile& f) : f_(f) {}

	void run(SavedState& st)
	{
		const ScptObject& root = f_.object(0);
		if (root.refs.size() < 4) return;
		state(root.refs[3], st, 0);
	}

private:
	const ScptFile& f_;
	std::map<int16_t, Value> memo_;

	const ScptObject& O(int16_t id) const { return f_.object(id); }

	bool isIdent(int16_t id) const
	{
		const ScptObject& o = O(id);
		return (o.tag == 0x0a || o.tag == 0x0b || o.tag == 0x0f) && o.kind == 0x30 && o.data.size() >= 2;
	}

	// the lower-case form (key) or the spelling as written (display)
	std::string identPart(int16_t id, bool display) const
	{
		const ScptObject& o = O(id);
		size_t n = be16(o.data, 0);
		std::string key = o.data.substr(2, n);
		if (!display) return key;
		if (o.data.size() >= 4 + n) {
			size_t m = be16(o.data, 2 + n);
			std::string d = o.data.substr(4 + n, m);
			if (!d.empty()) return d;
		}
		return key;
	}

	void state(int16_t id, SavedState& st, int depth)
	{
		if (depth > 50) return;
		const ScptObject& o = O(id);
		if (o.tag != 0x10 || o.refs.size() < 2 || O(o.refs[1]).tag != 0x10) return;
		const std::vector<int16_t>& names = O(o.refs[1]).refs;
		// handlers and script objects belong to the name they were declared with,
		// which is the first part of their record
		std::map<int16_t, std::string> owner;
		for (size_t k = 0; k < names.size() && k + 2 < o.refs.size(); k++) {
			if (!isIdent(names[k])) continue;
			const ScptObject& v = O(o.refs[k + 2]);
			if (v.tag == 0x0e && (v.kind == 0x10 || v.kind == 0x0f) && !v.refs.empty() && isIdent(v.refs[0])
				&& identPart(v.refs[0], false) == identPart(names[k], false))
				owner[o.refs[k + 2]] = identPart(names[k], true);
		}
		for (size_t k = 0; k < names.size() && k + 2 < o.refs.size(); k++) {
			if (!isIdent(names[k])) continue;
			int16_t vid = o.refs[k + 2];
			const ScptObject& v = O(vid);
			SavedState::Entry e;
			e.name = identPart(names[k], true);
			if (v.tag == 0x0e && (v.kind == 0x10 || v.kind == 0x0f)) {
				auto it = owner.find(vid);
				if (it == owner.end()) continue;  // not declared by this script
				bool isScript = v.kind == 0x0f;
				if (it->second == e.name) {
					if (!isScript || v.refs.size() < 4) continue;  // the handler itself
					e.kind = SavedState::Entry::Script;
					e.script = std::make_shared<SavedState>();
					state(v.refs[3], *e.script, depth + 1);
				} else {
					e.kind = isScript ? SavedState::Entry::ScriptRef : SavedState::Entry::HandlerRef;
					e.ref = it->second;
				}
			} else if (!value(vid, &e.value, 0)) {
				continue;
			}
			st.entries.push_back(e);
		}
	}

	bool value(int16_t id, Value* out, int depth)
	{
		auto m = memo_.find(id);
		if (m != memo_.end()) { *out = m->second; return true; }
		if (depth > 100) return false;
		const ScptObject& o = O(id);
		Value v;
		switch (o.tag) {
			case 0x03: v = Value::integer(int16_t(o.value)); break;
			case 0x07: v = Value::integer(int32_t(be32(o.data, 0))); break;
			case 0x08: {
				if (o.data.size() < 8) return false;
				uint64_t bits = (uint64_t(be32(o.data, 0)) << 32) | be32(o.data, 4);
				double d;
				memcpy(&d, &bits, sizeof d);
				v = Value::real(d);
				break;
			}
			case 0x0a: case 0x0b: case 0x0f:
				if (o.kind == 0x0a && o.data.size() == 4) {
					FourCC c = fourCC(o.data);
					v = c == fcc("msng") ? Value::missing() : Value::cls(c);
				} else if (o.kind == 0x0b && o.data.size() == 8) {
					FourCC type = fourCC(o.data), val = fourCC(o.data, 4);
					v = type == fcc("boov") ? Value::boolean(val == fcc("true")) : Value::constant(val);
				} else if (o.kind == 0x0d && o.data.size() >= 4) {
					if (!descriptor(o.data, &v)) return false;
				} else {
					return false;
				}
				break;
			case 0x0e:
				if (o.kind == 0xb1) {
					v = Value::text(o.refs.empty() ? std::string() : utf16be(O(o.refs[0]).data));
				} else if (o.kind == 0x04 && o.refs.size() >= 2) {
					// list: count, then a vector of the items (absent when empty)
					v = Value::newList();
					const ScptObject& items = O(o.refs[1]);
					if (items.tag == 0x0e && items.kind == 0x00) {
						for (int16_t item : items.refs) {
							Value x;
							if (!value(item, &x, depth + 1)) return false;
							v.list->items.push_back(x);
						}
					} else if (items.tag != 0x01) {
						return false;
					}
				} else {
					return false;
				}
				break;
			case 0x06: {
				// record: (label, value, rest) triples ending in an empty one
				v = Value::newRecord();
				for (int16_t cur = id; ; ) {
					const ScptObject& t = O(cur);
					if (t.tag != 0x06) return false;
					if (t.refs.empty()) break;
					if (t.refs.size() < 3) return false;
					RecordKey key;
					const ScptObject& label = O(t.refs[0]);
					if (isIdent(t.refs[0])) key.label = identPart(t.refs[0], true);
					else if (label.tag == 0x0a && label.kind == 0x0a && label.data.size() == 4) key.code = fourCC(label.data);
					else return false;
					Value x;
					if (!value(t.refs[1], &x, depth + 1)) return false;
					v.rec->fields.push_back({key, x});
					cur = t.refs[2];
				}
				break;
			}
			default:
				return false;
		}
		memo_[id] = v;
		*out = v;
		return true;
	}

	// typed data: dates, file URLs, and anything else as raw data
	static bool descriptor(const std::string& d, Value* out)
	{
		FourCC type = fourCC(d);
		std::string body = d.substr(4);
		if (type == fcc("ldt ")) {
			if (body.size() != 8) return false;
			*out = Value::date(double(int64_t((uint64_t(be32(body, 0)) << 32) | be32(body, 4))));
			return true;
		}
		if (type == fcc("furl")) {
			std::string url = body;
			if (url.compare(0, 7, "file://") == 0) url = url.substr(7);
			std::string path = percentDecode(url);
			if (path.size() > 1 && path.back() == '/') path.pop_back();
			*out = Value::file(VT::File, path);
			return true;
		}
		static const char* hex = "0123456789ABCDEF";
		std::string s = d.substr(0, 4);
		for (unsigned char c : body) { s += hex[c >> 4]; s += hex[c & 15]; }
		Value v;
		v.type = VT::Data;
		v.s = std::make_shared<const std::string>(s);
		*out = v;
		return true;
	}
};

} // namespace

void readScriptState(const std::string& bytes, SavedState* out)
{
	ScptFile f(bytes);
	*out = SavedState();
	StateReader(f).run(*out);
}

} // namespace as
