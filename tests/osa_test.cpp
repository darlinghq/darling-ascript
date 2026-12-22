// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Unit tests of the AppleScript component: the OSA calls as described in Apple's Open
// Scripting Architecture reference, and the value <-> descriptor conversion.

#include "../src/core/value.h"
#include "../src/host/posix_host.h"
#include "../src/osa/aedesc.h"
#include "../src/osa/component.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

using namespace as;
using namespace as::osa;

static int failures = 0, checks = 0;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { checks++; auto va_ = (a); auto vb_ = (b); if (!(va_ == vb_)) { failures++; fprintf(stderr, "%s:%d: CHECK_EQ failed: %s\n", __FILE__, __LINE__, #a " == " #b); } } while (0)

static AEDesc text(const std::string& s)
{
	AEDesc d;
	makeTextDesc(s, typeUnicodeText, &d);
	return d;
}

static std::string textOfDesc(const AEDesc& d)
{
	std::string s;
	CHECK(textOf(&d, &s));
	return s;
}

static SInt32 int32Of(const AEDesc& d)
{
	SInt32 v = 0;
	CHECK_EQ(d.descriptorType, typeSInt32);
	AEGetDescData(&d, &v, sizeof v);
	return v;
}

static SInt16 paramInt16(const AEDesc& rec, AEKeyword key)
{
	AEDesc d;
	SInt16 v = -1;
	if (AEGetParamDesc(&rec, key, typeWildCard, &d) == 0) {
		CHECK_EQ(d.descriptorType, typeSInt16);
		AEGetDescData(&d, &v, sizeof v);
		AEDisposeDesc(&d);
	}
	return v;
}

// ---- value <-> descriptor ----

static Value roundTrip(const Value& v)
{
	AEDesc d;
	CHECK_EQ(valueToDesc(v, &d), noErr);
	Value back;
	CHECK_EQ(descToValue(&d, &back), noErr);
	AEDisposeDesc(&d);
	return back;
}

static void testDescriptorTypes()
{
	struct { Value v; DescType type; } cases[] = {
		{Value::integer(42), typeSInt32},
		{Value::real(2.5), typeIEEE64BitFloatingPoint},
		{Value::text("h\xC3\xA9llo \xF0\x9F\x98\x80"), typeUnicodeText},
		{Value::boolean(true), typeBoolean},
		{Value::date(3000000000.0), typeLongDateTime},
		{Value::cls(code("ctxt")), typeType},
		{Value::constant(code("yes ")), typeEnumerated},
		{Value::missing(), typeType},
		{Value::null(), typeNull},
		{Value::newList({Value::integer(1)}), typeAEList},
		{Value::newRecord(), typeAERecord},
		{Value::file(VT::File, "/tmp/a b"), typeFileURL},
	};
	for (auto& c : cases) {
		AEDesc d;
		CHECK_EQ(valueToDesc(c.v, &d), noErr);
		CHECK_EQ(d.descriptorType, c.type);
		AEDisposeDesc(&d);
	}
}

static void testRoundTrips()
{
	CHECK_EQ(roundTrip(Value::integer(-7)).i, -7);
	CHECK(roundTrip(Value::real(0.125)).r == 0.125);
	CHECK_EQ(roundTrip(Value::text("h\xC3\xA9llo \xF0\x9F\x98\x80")).str(), std::string("h\xC3\xA9llo \xF0\x9F\x98\x80"));
	CHECK(roundTrip(Value::boolean(false)).type == VT::Boolean);
	CHECK(*roundTrip(Value::date(3000000000.0)).d == 3000000000.0);
	CHECK(roundTrip(Value::missing()).type == VT::Missing);
	CHECK(roundTrip(Value::null()).type == VT::Null);
	CHECK_EQ(roundTrip(Value::cls(code("ctxt"))).i, (long long) code("ctxt"));
	CHECK_EQ(roundTrip(Value::file(VT::File, "/tmp/a b%")).str(), std::string("/tmp/a b%"));

	Value l = Value::newList({Value::integer(1), Value::text("a"), Value::newList({Value::real(2.5)})});
	Value lb = roundTrip(l);
	CHECK(lb.type == VT::List);
	CHECK_EQ(sourceForm(lb), std::string("{1, \"a\", {2.5}}"));

	// keyword fields stay keyed; user labels travel in the usrf list
	Value r = Value::newRecord();
	RecordKey name;
	name.code = code("pnam");
	RecordKey user;
	user.label = "myField";
	r.rec->fields.push_back({name, Value::text("x")});
	r.rec->fields.push_back({user, Value::integer(3)});
	AEDesc d;
	CHECK_EQ(valueToDesc(r, &d), noErr);
	AEDesc u;
	CHECK_EQ(AEGetParamDesc(&d, keyASUserRecordFields, typeWildCard, &u), noErr);
	long n = 0;
	AECountItems(&u, &n);
	CHECK_EQ(n, 2L);
	AEDisposeDesc(&u);
	Value rb;
	CHECK_EQ(descToValue(&d, &rb), noErr);
	AEDisposeDesc(&d);
	CHECK_EQ(sourceForm(rb), std::string("{name:\"x\", myField:3}"));

	// integers out of AppleScript's integer range become reals
	SInt32 big = 1 << 30;
	AEDesc bd;
	AECreateDesc(typeSInt32, &big, sizeof big, &bd);
	Value bv;
	descToValue(&bd, &bv);
	AEDisposeDesc(&bd);
	CHECK(bv.type == VT::Real && bv.r == double(big));

	// types without a value kind are kept as data
	AEDesc raw;
	AECreateDesc(code("abcd"), "\x01\xff", 2, &raw);
	Value rv;
	descToValue(&raw, &rv);
	CHECK(rv.type == VT::Data);
	CHECK_EQ(sourceForm(rv), std::string("«data abcd01FF»"));
	AEDesc again;
	CHECK_EQ(valueToDesc(rv, &again), noErr);
	CHECK_EQ(again.descriptorType, code("abcd"));
	CHECK_EQ(AEGetDescDataSize(&again), Size(2));
	AEDisposeDesc(&raw);
	AEDisposeDesc(&again);
}

// ---- the component ----

static void testCompileExecuteDisplay(AppleScriptComponent& c)
{
	AEDesc src = text("set x to {1, \"two\"}\nx & 3");
	OSAID script = kOSANullScript;
	CHECK_EQ(c.compile(&src, kOSAModeNull, &script), noErr);
	CHECK(script != kOSANullScript);
	AEDisposeDesc(&src);

	OSAID result = kOSANullScript;
	CHECK_EQ(c.execute(script, kOSANullScript, kOSAModeNull, &result), noErr);
	CHECK(result != kOSANullScript);

	AEDesc shown;
	CHECK_EQ(c.display(result, typeUnicodeText, kOSAModeNull, &shown), noErr);
	CHECK_EQ(textOfDesc(shown), std::string("{1, \"two\", 3}"));
	AEDisposeDesc(&shown);
	CHECK_EQ(c.display(result, typeUnicodeText, kOSAModeDisplayForHumans, &shown), noErr);
	CHECK_EQ(textOfDesc(shown), std::string("1, two, 3"));
	AEDisposeDesc(&shown);

	AEDesc asDesc;
	CHECK_EQ(c.coerceToDesc(result, typeWildCard, kOSAModeNull, &asDesc), noErr);
	CHECK_EQ(asDesc.descriptorType, typeAEList);
	long n = 0;
	AECountItems(&asDesc, &n);
	CHECK_EQ(n, 3L);
	AEDisposeDesc(&asDesc);

	AEDesc source;
	CHECK_EQ(c.getSource(script, typeUnicodeText, &source), noErr);
	CHECK_EQ(textOfDesc(source), std::string("set x to {1, \"two\"}\nx & 3"));
	AEDisposeDesc(&source);

	// recompiling into the same ID replaces the script
	AEDesc src2 = text("6 * 7");
	OSAID same = script;
	CHECK_EQ(c.compile(&src2, kOSAModeNull, &same), noErr);
	CHECK_EQ(same, script);
	AEDisposeDesc(&src2);
	OSAID r2;
	CHECK_EQ(c.execute(script, kOSANullScript, kOSAModeNull, &r2), noErr);
	CHECK_EQ(c.display(r2, typeUnicodeText, kOSAModeNull, &shown), noErr);
	CHECK_EQ(textOfDesc(shown), std::string("42"));
	AEDisposeDesc(&shown);

	CHECK_EQ(c.dispose(result), noErr);
	CHECK_EQ(c.dispose(r2), noErr);
	CHECK_EQ(c.dispose(script), noErr);
	CHECK_EQ(c.dispose(script), errOSAInvalidID);
	CHECK_EQ(c.execute(script, kOSANullScript, kOSAModeNull, &result), errOSAInvalidID);
}

static void testNoResult(AppleScriptComponent& c)
{
	AEDesc src = text("local x");
	OSAID result = 99;
	CHECK_EQ(c.compileExecute(&src, kOSANullScript, kOSAModeNull, &result), noErr);
	CHECK_EQ(result, kOSANullScript);
	AEDisposeDesc(&src);
}

static void testSyntaxError(AppleScriptComponent& c)
{
	AEDesc src = text("set x to\n1 +");
	OSAID script = kOSANullScript;
	CHECK_EQ(c.compile(&src, kOSAModeNull, &script), errOSAScriptError);
	AEDisposeDesc(&src);
	AEDesc d;
	CHECK_EQ(c.scriptError(kOSAErrorNumber, typeSInt32, &d), noErr);
	CHECK_EQ(int32Of(d), -2741);
	AEDisposeDesc(&d);
	CHECK_EQ(c.scriptError(kOSAErrorMessage, typeUnicodeText, &d), noErr);
	CHECK(textOfDesc(d).find("Expected") == 0);
	AEDisposeDesc(&d);
	CHECK_EQ(c.scriptError(kOSAErrorRange, typeOSAErrorRange, &d), noErr);
	CHECK_EQ(d.descriptorType, typeOSAErrorRange);
	// the end of line after "to"
	CHECK_EQ(paramInt16(d, keyOSASourceStart), SInt16(8));
	CHECK_EQ(paramInt16(d, keyOSASourceEnd), SInt16(9));
	AEDisposeDesc(&d);
	CHECK_EQ(c.scriptError(code("zzzz"), typeWildCard, &d), errOSABadSelector);
}

static void testRuntimeError(AppleScriptComponent& c)
{
	AEDesc src = text("set s to \"é\"\nerror \"bad\" number 42 from s partial result {1} to integer");
	OSAID script = kOSANullScript, result = kOSANullScript;
	CHECK_EQ(c.compile(&src, kOSAModeNull, &script), noErr);
	AEDisposeDesc(&src);
	CHECK_EQ(c.execute(script, kOSANullScript, kOSAModeNull, &result), errOSAScriptError);
	AEDesc d;
	c.scriptError(kOSAErrorNumber, typeSInt32, &d);
	CHECK_EQ(int32Of(d), 42);
	AEDisposeDesc(&d);
	c.scriptError(kOSAErrorMessage, typeUnicodeText, &d);
	CHECK_EQ(textOfDesc(d), std::string("bad"));
	AEDisposeDesc(&d);
	c.scriptError(kOSAErrorOffendingObject, typeWildCard, &d);
	CHECK_EQ(textOfDesc(d), std::string("\xC3\xA9"));
	AEDisposeDesc(&d);
	c.scriptError(kOSAErrorPartialResult, typeWildCard, &d);
	CHECK_EQ(d.descriptorType, typeAEList);
	AEDisposeDesc(&d);
	c.scriptError(kOSAErrorExpectedType, typeWildCard, &d);
	CHECK_EQ(d.descriptorType, typeType);
	AEDisposeDesc(&d);
	// the range counts UTF-16 units of the source (the é is one unit, two bytes):
	// the message "bad" on line 2, as osascript reports it
	c.scriptError(kOSAErrorRange, typeOSAErrorRange, &d);
	CHECK_EQ(paramInt16(d, keyOSASourceStart), SInt16(19));
	CHECK_EQ(paramInt16(d, keyOSASourceEnd), SInt16(24));
	AEDisposeDesc(&d);
	c.dispose(script);
}

static void testCoerceFromDesc(AppleScriptComponent& c)
{
	AEDesc d = text("abc");
	OSAID v;
	CHECK_EQ(c.coerceFromDesc(&d, kOSAModeNull, &v), noErr);
	AEDisposeDesc(&d);
	AEDesc shown;
	CHECK_EQ(c.display(v, typeUnicodeText, kOSAModeNull, &shown), noErr);
	CHECK_EQ(textOfDesc(shown), std::string("\"abc\""));
	AEDisposeDesc(&shown);
	c.dispose(v);
}

static void testLoad(AppleScriptComponent& c, const std::string& scptPath)
{
	// source text stored as the script data
	AEDesc t = text("2 + 2");
	OSAID s;
	CHECK_EQ(c.load(&t, kOSAModeNull, &s), noErr);
	AEDisposeDesc(&t);
	OSAID r;
	CHECK_EQ(c.execute(s, kOSANullScript, kOSAModeNull, &r), noErr);
	AEDesc shown;
	c.display(r, typeUnicodeText, kOSAModeNull, &shown);
	CHECK_EQ(textOfDesc(shown), std::string("4"));
	AEDisposeDesc(&shown);

	// a compiled script written by osacompile
	std::ifstream in(scptPath, std::ios::binary);
	CHECK(bool(in));
	std::stringstream ss;
	ss << in.rdbuf();
	std::string bytes = ss.str();
	AEDesc data;
	AECreateDesc(typeOSAGenericStorage, bytes.data(), Size(bytes.size()), &data);
	OSAID compiled;
	CHECK_EQ(c.load(&data, kOSAModeNull, &compiled), noErr);
	AEDisposeDesc(&data);
	CHECK_EQ(c.execute(compiled, kOSANullScript, kOSAModeNull, &r), noErr);
	c.display(r, typeUnicodeText, kOSAModeNull, &shown);
	CHECK_EQ(textOfDesc(shown), std::string("5"));
	AEDisposeDesc(&shown);

	AEDesc junk;
	AECreateDesc(typeOSAGenericStorage, "nope", 4, &junk);
	CHECK_EQ(c.load(&junk, kOSAModeNull, &compiled), errOSABadStorageType);
	AEDisposeDesc(&junk);
	AECreateDesc(code("abcd"), "x", 1, &junk);
	CHECK_EQ(c.load(&junk, kOSAModeNull, &compiled), errOSABadStorageType);
	AEDisposeDesc(&junk);
}

int main(int argc, char** argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: osa_test CORPUS_SCPT_DIR\n");
		return 2;
	}
	std::string dir = argv[1];
	testDescriptorTypes();
	testRoundTrips();
	PosixHost host;
	AppleScriptComponent c(&host, LocaleSettings());
	testCompileExecuteDisplay(c);
	testNoResult(c);
	testSyntaxError(c);
	testRuntimeError(c);
	testCoerceFromDesc(c);
	testLoad(c, dir + "/arith__add_int.scpt");
	printf("osa_test: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
