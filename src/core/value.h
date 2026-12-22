// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// AppleScript values.
//
// Every value kind corresponds to an Apple Event descriptor type, so that the later OSA
// component can convert between runtime values and AEDescs without loss:
//
//   Integer    typeSInt32 'long'          Real       typeIEEE64BitFloatingPoint 'doub'
//   Text       typeUnicodeText 'utxt'     Boolean    typeBoolean 'bool'
//   List       typeAEList 'list'          Record     typeAERecord 'reco'
//   Date       typeLongDateTime 'ldt '    Class      typeType 'type'
//   Constant   typeEnumerated 'enum'      Missing    typeType 'msng'
//   Null       typeNull 'null'            Reference  typeObjectSpecifier 'obj '
//   Script     typeScript 'scpt'          Handler    (no descriptor; script-internal)
//   Alias      typeAlias 'alis'           File       typeFileURL 'furl'
//   Data       any other descriptor type, kept as raw bytes («data xxxx...»)
//
// Record keys are either a four-character property code (for terms such as "name" or
// "class") or a user identifier; user-labelled fields map to the 'usrf' list in an
// AERecord, as the AppleScript Language Guide describes for user-defined record labels.

#ifndef AS_VALUE_H
#define AS_VALUE_H

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace as {

typedef uint32_t FourCC;

constexpr FourCC fcc(const char (&s)[5])
{
	return (FourCC(uint8_t(s[0])) << 24) | (FourCC(uint8_t(s[1])) << 16) | (FourCC(uint8_t(s[2])) << 8) | FourCC(uint8_t(s[3]));
}

enum class VT {
	Integer, Real, Text, Boolean, List, Record, Date, Class, Constant, Missing, Null,
	Reference, Script, Handler, Alias, File, Data, Application,
};

struct Value;
struct ListData;
struct RecordData;
struct RefData;
struct ScriptObject;
struct HandlerValue;

struct Value {
	VT type = VT::Missing;
	long long i = 0;       // Integer, Boolean, Class/Constant code
	double r = 0;          // Real
	std::shared_ptr<double> d; // Date: seconds since 1904-01-01 00:00 local time; dates are shared like lists
	std::shared_ptr<const std::string> s; // Text, Class/Constant name, Alias/File path, Data, Application name
	std::shared_ptr<ListData> list;
	std::shared_ptr<RecordData> rec;
	std::shared_ptr<RefData> ref;
	std::shared_ptr<ScriptObject> script;
	std::shared_ptr<HandlerValue> handler;

	static Value integer(long long v) { Value x; x.type = VT::Integer; x.i = v; return x; }
	static Value real(double v) { Value x; x.type = VT::Real; x.r = v; return x; }
	static Value number(double v);   // integer if it fits AppleScript's integer range
	static Value text(std::string v) { Value x; x.type = VT::Text; x.s = std::make_shared<const std::string>(std::move(v)); return x; }
	static Value boolean(bool v) { Value x; x.type = VT::Boolean; x.i = v; return x; }
	static Value missing() { return Value(); }
	static Value null() { Value x; x.type = VT::Null; return x; }
	static Value date(double secs) { Value x; x.type = VT::Date; x.d = std::make_shared<double>(secs); return x; }
	static Value cls(FourCC code);
	static Value constant(FourCC code);
	static Value newList(std::vector<Value> items = {});
	static Value newRecord();
	static Value file(VT kind, std::string posixPath) { Value x; x.type = kind; x.s = std::make_shared<const std::string>(std::move(posixPath)); return x; }

	static Value application(std::string name) { Value x; x.type = VT::Application; x.s = std::make_shared<const std::string>(std::move(name)); return x; }

	const std::string& str() const { return *s; }
	bool isNumber() const { return type == VT::Integer || type == VT::Real; }
	double num() const { return type == VT::Integer ? double(i) : r; }
};

// AppleScript integers are 30-bit signed values on the original; larger results become reals.
constexpr long long kMaxInt = 536870911;
constexpr long long kMinInt = -536870912;

struct ListData {
	std::vector<Value> items;
};

struct RecordKey {
	FourCC code = 0;       // property code, or 0 for a user label
	std::string label;     // user label (canonical spelling)
	bool operator==(const RecordKey& o) const;
};

struct RecordData {
	std::vector<std::pair<RecordKey, Value>> fields;
	Value* find(const RecordKey& k);
};

// A storage location that can be read and written through a reference.
struct Box {
	Value v;
	bool defined = false;
};
typedef std::shared_ptr<Box> BoxP;

// Object specifier.  For values inside the script ("item 2 of {1, 2}") the container is
// a value or a variable box; references to application objects would carry an Apple
// Event target in a later phase.
enum class RefForm { Variable, Index, Range, Every, Property, Some, Middle, Id, Name, Filter };

struct RefData {
	RefForm form;
	FourCC elemClass = 0;         // element class ('cobj', 'cha ', ...)
	std::string elemName;          // display name of the element class ("item")
	BoxP box;                      // RefForm::Variable: the variable
	std::string varName;
	std::shared_ptr<RefData> containerRef; // container given as a reference
	Value container;               // container given as a value
	Value key, key2;               // index / range / property code / id
	RecordKey prop;                // RefForm::Property
	std::string test;              // RefForm::Filter: the test as written back ("it > 1")
};

// Class and constant terms.
struct Term {
	FourCC code;
	const char* name;
	bool isClass;
};
const Term* termByCode(FourCC code);
const Term* termByName(const std::string& lowerName);
std::string fourCCString(FourCC c);

// Formatting.  sourceForm produces what "osascript -s s" prints; humanForm what plain
// osascript prints.
std::string sourceForm(const Value& v);
std::string humanForm(const Value& v);
std::string formatReal(double d);
std::string formatRealAsText(double d, char decimal);
std::string recordLabel(const RecordKey& k);

} // namespace as

#endif
