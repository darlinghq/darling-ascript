// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later

#include "value.h"
#include "parser.h"
#include "runtime.h"
#include "text.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace as {

Value Value::number(double v)
{
	if (std::floor(v) == v && v >= kMinInt && v <= kMaxInt)
		return integer((long long) v);
	return real(v);
}

Value Value::cls(FourCC code)
{
	Value x;
	x.type = VT::Class;
	x.i = code;
	return x;
}

Value Value::constant(FourCC code)
{
	Value x;
	x.type = VT::Constant;
	x.i = code;
	return x;
}

Value Value::newList(std::vector<Value> items)
{
	Value x;
	x.type = VT::List;
	x.list = std::make_shared<ListData>();
	x.list->items = std::move(items);
	return x;
}

Value Value::newRecord()
{
	Value x;
	x.type = VT::Record;
	x.rec = std::make_shared<RecordData>();
	return x;
}

bool RecordKey::operator==(const RecordKey& o) const
{
	if (code != o.code) return false;
	if (code) return true;
	return textEquals(label, o.label, kDefaultCompareFlags);
}

Value* RecordData::find(const RecordKey& k)
{
	for (auto& f : fields)
		if (f.first == k)
			return &f.second;
	return nullptr;
}

// Terms known to the language core.  Codes follow the public AppleScript and Apple
// Event Registry four-character codes found in the SDK headers (AEDataModel.h,
// AERegistry.h, ASRegistry.h).
static const Term kTerms[] = {
	// classes
	{fcc("long"), "integer", true},
	{fcc("doub"), "real", true},
	{fcc("ctxt"), "text", true},
	{fcc("TEXT"), "string", true},
	{fcc("utxt"), "Unicode text", true},
	{fcc("list"), "list", true},
	{fcc("reco"), "record", true},
	{fcc("bool"), "boolean", true},
	{fcc("ldt "), "date", true},
	{fcc("pcls"), "class", true},
	{fcc("enum"), "constant", true},
	{fcc("nmbr"), "number", true},
	{fcc("hand"), "handler", true},
	{fcc("scpt"), "script", true},
	{fcc("obj "), "reference", true},
	{fcc("alis"), "alias", true},
	{fcc("file"), "file", true},
	{fcc("cobj"), "item", true},
	{fcc("cha "), "character", true},
	{fcc("cwor"), "word", true},
	{fcc("cpar"), "paragraph", true},
	{fcc("citm"), "text item", true},
	{fcc("mnth"), "month", true},
	{fcc("wkdy"), "weekday", true},
	{fcc("capp"), "application", true},
	{fcc("****"), "anything", true},
	{fcc("msng"), "missing value", true},
	{fcc("null"), "null", true},
	{fcc("prop"), "property", true},
	{fcc("type"), "type class", true},
	{fcc("data"), "data", true},
	{fcc("vers"), "version", true},
	{fcc("cura"), "current application", false},
	// constants
	{fcc("yes "), "yes", false},
	{fcc("no  "), "no", false},
	{fcc("ask "), "ask", false},
	{fcc("jan "), "January", true},
	{fcc("feb "), "February", true},
	{fcc("mar "), "March", true},
	{fcc("apr "), "April", true},
	{fcc("may "), "May", true},
	{fcc("jun "), "June", true},
	{fcc("jul "), "July", true},
	{fcc("aug "), "August", true},
	{fcc("sep "), "September", true},
	{fcc("oct "), "October", true},
	{fcc("nov "), "November", true},
	{fcc("dec "), "December", true},
	{fcc("mon "), "Monday", true},
	{fcc("tue "), "Tuesday", true},
	{fcc("wed "), "Wednesday", true},
	{fcc("thu "), "Thursday", true},
	{fcc("fri "), "Friday", true},
	{fcc("sat "), "Saturday", true},
	{fcc("sun "), "Sunday", true},
	{fcc("case"), "case", false},
	{fcc("diac"), "diacriticals", false},
	{fcc("whit"), "white space", false},
	{fcc("hyph"), "hyphens", false},
	{fcc("punc"), "punctuation", false},
	{fcc("nume"), "numeric strings", false},
	{fcc("expa"), "expansion", false},
	{fcc("rmte"), "application responses", false},
	{0, nullptr, false},
};

const Term* termByCode(FourCC code)
{
	for (const Term* t = kTerms; t->name; t++)
		if (t->code == code)
			return t;
	return nullptr;
}

const Term* termByName(const std::string& lowerName)
{
	for (const Term* t = kTerms; t->name; t++) {
		std::string n = t->name;
		for (auto& c : n) c = tolower((unsigned char) c);
		if (n == lowerName)
			return t;
	}
	return nullptr;
}

std::string fourCCString(FourCC c)
{
	std::string s;
	for (int k = 3; k >= 0; k--)
		s += char((c >> (k * 8)) & 0xFF);
	return s;
}

// Real formatting as observed from the original: values with 0.001 < |x| < 10000 are
// printed in fixed notation with up to 12 decimals, others in exponent notation with up
// to 14 mantissa decimals (12 when coerced to text).  Trailing zeros are dropped but at
// least one decimal is kept.
static std::string stripZeros(std::string m)
{
	size_t dot = m.find('.');
	if (dot == std::string::npos)
		return m + ".0";
	size_t e = m.size();
	while (e > dot + 2 && m[e - 1] == '0') e--;
	return m.substr(0, e);
}

static std::string formatRealDigits(double d, int expDigits, char decimal)
{
	if (d == 0 || std::isnan(d))
		return std::string("0") + decimal + "0";
	double a = std::fabs(d);
	std::string out;
	char buf[64];
	if (a > 0.001 && a < 10000) {
		snprintf(buf, sizeof buf, "%.12f", d);
		out = stripZeros(buf);
		if (out == "-0.0") out = "0.0";
	} else {
		snprintf(buf, sizeof buf, "%.*e", expDigits, d);
		std::string s = buf;
		size_t e = s.find('e');
		std::string mant = stripZeros(s.substr(0, e));
		int ex = atoi(s.c_str() + e + 1);
		if (mant == "10.0" || mant == "-10.0") { // rounding carried into another digit
			mant = mant[0] == '-' ? "-1.0" : "1.0";
			ex++;
		}
		snprintf(buf, sizeof buf, "E%c%d", ex < 0 ? '-' : '+', ex < 0 ? -ex : ex);
		out = mant + buf;
	}
	if (decimal != '.') {
		size_t p = out.find('.');
		if (p != std::string::npos) out[p] = decimal;
	}
	return out;
}

std::string formatReal(double d)
{
	return formatRealDigits(d, 14, '.');
}

std::string formatRealAsText(double d, char decimal)
{
	return formatRealDigits(d, 12, decimal);
}

static bool isPlainIdentifier(const std::string& s)
{
	if (s.empty()) return false;
	for (size_t i = 0; i < s.size(); i++) {
		unsigned char c = s[i];
		if (c >= 0x80) return false;
		if (!(isalpha(c) || c == '_' || (i && isdigit(c)))) return false;
	}
	return !isReservedWord(s);
}

std::string recordLabel(const RecordKey& k)
{
	if (k.code) {
		const char* n = propertyName(k.code);
		if (n) return n;
		return "«property " + fourCCString(k.code) + "»";
	}
	if (isPlainIdentifier(k.label))
		return k.label;
	return "|" + k.label + "|";
}

static std::string quoteText(const std::string& s)
{
	std::string out = "\"";
	for (char c : s) {
		if (c == '"' || c == '\\') out += '\\';
		out += c;
	}
	return out + "\"";
}

static std::string termName(FourCC code, bool isClass)
{
	const Term* t = termByCode(code);
	if (t) return t->name;
	return std::string(isClass ? "«class " : "«constant ") + fourCCString(code) + "»";
}

static std::string refForm(const RefData& r, bool source);

static std::string form(const Value& v, bool source, bool top)
{
	switch (v.type) {
		case VT::Integer: return std::to_string(v.i);
		case VT::Real: return formatReal(v.r);
		case VT::Text: return source ? quoteText(v.str()) : v.str();
		case VT::Boolean: return v.i ? "true" : "false";
		case VT::List: {
			std::string out = source ? "{" : "";
			for (size_t k = 0; k < v.list->items.size(); k++) {
				if (k) out += ", ";
				out += form(v.list->items[k], source, false);
			}
			return source ? out + "}" : out;
		}
		case VT::Record: {
			std::string out = source ? "{" : "";
			for (size_t k = 0; k < v.rec->fields.size(); k++) {
				if (k) out += ", ";
				const RecordKey& key = v.rec->fields[k].first;
				out += source ? recordLabel(key) : (key.code ? recordLabel(key) : key.label);
				out += ":";
				out += form(v.rec->fields[k].second, source, false);
			}
			return source ? out + "}" : out;
		}
		case VT::Date: {
			std::string d = formatDate(*v.d);
			return source ? "date " + quoteText(d) : "date " + d;
		}
		case VT::Class: return termName(FourCC(v.i), true);
		case VT::Constant: return termName(FourCC(v.i), false);
		case VT::Missing: return "missing value";
		case VT::Null: return "null";
		case VT::Reference: return refForm(*v.ref, source);
		case VT::Script: {
			std::string name = scriptName(v);
			if (name.empty()) return "«script»";
			if (!source && top) return name;
			return "«script " + name + "»";
		}
		case VT::Handler: return "«handler " + handlerName(v) + "»";
		case VT::Alias: return source ? "alias " + quoteText(posixToHFS(v.str())) : "alias " + posixToHFS(v.str());
		case VT::File: return source ? "file " + quoteText(posixToHFS(v.str())) : "file " + posixToHFS(v.str());
		case VT::Data: return "«data " + v.str() + "»";
		case VT::Application: return "application " + quoteText(v.str());
	}
	return "?";
}

static std::string refForm(const RefData& r, bool source)
{
	std::string cont;
	if (r.form == RefForm::Variable)
		return r.varName + " of «script»";
	if (r.containerRef) cont = refForm(*r.containerRef, source);
	else cont = form(r.container, source, false);
	if (r.form == RefForm::Filter)
		return cont + " whose " + r.test;
	std::string what;
	switch (r.form) {
		case RefForm::Index: what = r.elemName + " " + form(r.key, source, false); break;
		case RefForm::Range: what = r.elemName + "s " + form(r.key, source, false) + " thru " + form(r.key2, source, false); break;
		case RefForm::Every: what = "every " + r.elemName; break;
		case RefForm::Some: what = "some " + r.elemName; break;
		case RefForm::Middle: what = "middle " + r.elemName; break;
		case RefForm::Id: what = r.elemName + " id " + form(r.key, source, false); break;
		case RefForm::Name: what = r.elemName + " " + form(r.key, true, false); break;
		case RefForm::Property: what = recordLabel(r.prop); break;
		default: break;
	}
	return what + " of " + cont;
}

std::string sourceForm(const Value& v)
{
	return form(v, true, true);
}

std::string humanForm(const Value& v)
{
	return form(v, false, true);
}

} // namespace as
