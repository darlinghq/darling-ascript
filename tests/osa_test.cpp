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
#include <vector>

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

	// a compiled script that osascript ran once: the saved property and global
	// values come back
	std::ifstream ran(scptPath.substr(0, scptPath.rfind('/')) + "/../scpt-state/glob.scpt", std::ios::binary);
	CHECK(bool(ran));
	std::stringstream rs;
	rs << ran.rdbuf();
	std::string ranBytes = rs.str();
	AECreateDesc(typeOSAGenericStorage, ranBytes.data(), Size(ranBytes.size()), &data);
	CHECK_EQ(c.load(&data, kOSAModeNull, &compiled), noErr);
	AEDisposeDesc(&data);
	CHECK_EQ(c.execute(compiled, kOSANullScript, kOSAModeNull, &r), noErr);
	c.display(r, typeUnicodeText, kOSAModeNull, &shown);
	CHECK_EQ(textOfDesc(shown), std::string("{1, \"ab\", 5}"));
	AEDisposeDesc(&shown);
	// stored in our form, the next run continues from there
	CHECK_EQ(c.store(compiled, typeOSAGenericStorage, kOSAModeNull, &data), noErr);
	OSAID reloaded;
	CHECK_EQ(c.load(&data, kOSAModeNull, &reloaded), noErr);
	AEDisposeDesc(&data);
	CHECK_EQ(c.execute(reloaded, kOSANullScript, kOSAModeNull, &r), noErr);
	c.display(r, typeUnicodeText, kOSAModeNull, &shown);
	CHECK_EQ(textOfDesc(shown), std::string("{2, \"abb\", 5}"));
	AEDisposeDesc(&shown);

	AEDesc junk;
	AECreateDesc(typeOSAGenericStorage, "nope", 4, &junk);
	CHECK_EQ(c.load(&junk, kOSAModeNull, &compiled), errOSABadStorageType);
	AEDisposeDesc(&junk);
	AECreateDesc(code("abcd"), "x", 1, &junk);
	CHECK_EQ(c.load(&junk, kOSAModeNull, &compiled), errOSABadStorageType);
	AEDisposeDesc(&junk);
}

// ---- contexts, properties, handlers ----

static OSAID compileOK(AppleScriptComponent& c, const std::string& src, SInt32 mode = kOSAModeNull, OSAID id = kOSANullScript)
{
	AEDesc d = text(src);
	CHECK_EQ(c.compile(&d, mode, &id), noErr);
	AEDisposeDesc(&d);
	return id;
}

static std::string run(AppleScriptComponent& c, OSAID script, OSAID context = kOSANullScript)
{
	OSAID r = kOSANullScript;
	OSAError err = c.execute(script, context, kOSAModeNull, &r);
	if (err) {
		AEDesc m;
		c.scriptError(kOSAErrorMessage, typeUnicodeText, &m);
		std::string s = "error: " + textOfDesc(m);
		AEDisposeDesc(&m);
		return s;
	}
	if (r == kOSANullScript) return "";
	AEDesc shown;
	c.display(r, typeUnicodeText, kOSAModeNull, &shown);
	std::string s = textOfDesc(shown);
	AEDisposeDesc(&shown);
	c.dispose(r);
	return s;
}

static std::vector<std::string> names(const AEDescList& l)
{
	std::vector<std::string> out;
	long n = 0;
	AECountItems(&l, &n);
	for (long k = 1; k <= n; k++) {
		AEDesc d;
		AEKeyword key;
		AEGetNthDesc(&l, k, typeWildCard, &key, &d);
		out.push_back(textOfDesc(d));
		AEDisposeDesc(&d);
	}
	return out;
}

static void testContexts(AppleScriptComponent& c)
{
	// a context made by OSAMakeContext holds the globals of scripts run in it
	AEDesc name = text("ctx");
	OSAID ctx;
	CHECK_EQ(c.makeContext(&name, kOSANullScript, &ctx), noErr);
	AEDisposeDesc(&name);
	OSAID setter = compileOK(c, "global g\nset g to 41");
	OSAID getter = compileOK(c, "global g\ng + 1");
	CHECK_EQ(run(c, setter, ctx), std::string("41"));
	CHECK_EQ(run(c, getter, ctx), std::string("42"));
	// without the context the global is not defined
	CHECK_EQ(run(c, getter), std::string("error: The variable g is not defined."));

	// properties and handlers of a context are visible to scripts run in it
	OSAID lib = compileOK(c, "property base : 10\non twice(x)\n\treturn x * 2\nend twice", kOSAModeCompileIntoContext);
	OSAID user = compileOK(c, "twice(base) + 1");
	CHECK_EQ(run(c, user, lib), std::string("21"));
	CHECK_EQ(run(c, user), std::string("error: The variable base is not defined."));

	// augmenting keeps the current property values and adds new definitions
	OSAID bump = compileOK(c, "set base to base + 5");
	CHECK_EQ(run(c, bump, lib), std::string("15"));
	OSAID same = compileOK(c, "property base : 0\nproperty extra : 3\non thrice(x)\n\treturn x * 3\nend thrice",
		kOSAModeCompileIntoContext | kOSAModeAugmentContext, lib);
	CHECK_EQ(same, lib);
	OSAID user2 = compileOK(c, "{base, extra, twice(1), thrice(1)}");
	CHECK_EQ(run(c, user2, lib), std::string("{15, 3, 2, 3}"));

	AEDescList l;
	CHECK_EQ(c.getPropertyNames(kOSAModeNull, lib, &l), noErr);
	CHECK(names(l) == std::vector<std::string>({"base", "extra"}));
	AEDisposeDesc(&l);
	CHECK_EQ(c.getHandlerNames(kOSAModeNull, lib, &l), noErr);
	CHECK(names(l) == std::vector<std::string>({"thrice", "twice"}));
	AEDisposeDesc(&l);

	CHECK_EQ(c.execute(user, 9999, kOSAModeNull, nullptr), errOSAInvalidID);
	for (OSAID id : {ctx, setter, getter, lib, user, bump, user2}) c.dispose(id);
}

static void testProperties(AppleScriptComponent& c)
{
	OSAID s = compileOK(c, "property Count_Me : 1\nproperty label : \"a\"\nset Count_Me to Count_Me + 1\nreturn {Count_Me, label}");
	AEDesc n = text("count_me");
	OSAID v;
	CHECK_EQ(c.getProperty(kOSAModeNull, s, &n, &v), noErr);
	AEDesc shown;
	c.display(v, typeUnicodeText, kOSAModeNull, &shown);
	CHECK_EQ(textOfDesc(shown), std::string("1"));
	AEDisposeDesc(&shown);
	c.dispose(v);

	// set from a value made from a descriptor
	AEDesc d = text("b");
	OSAID b;
	c.coerceFromDesc(&d, kOSAModeNull, &b);
	AEDisposeDesc(&d);
	AEDesc label = text("label");
	CHECK_EQ(c.setProperty(kOSAModeNull, s, &label, b), noErr);
	CHECK_EQ(run(c, s), std::string("{2, \"b\"}"));

	// undefined names: kOSAModeDontDefine refuses, otherwise a property is made
	AEDesc fresh = text("Fresh");
	CHECK_EQ(c.setProperty(kOSAModeDontDefine, s, &fresh, b), errOSAScriptError);
	AEDesc num;
	c.scriptError(kOSAErrorNumber, typeSInt32, &num);
	CHECK_EQ(int32Of(num), -2753);
	AEDisposeDesc(&num);
	CHECK_EQ(c.getProperty(kOSAModeNull, s, &fresh, &v), errOSAScriptError);
	CHECK_EQ(c.setProperty(kOSAModeNull, s, &fresh, b), noErr);
	CHECK_EQ(c.getProperty(kOSAModeNull, s, &fresh, &v), noErr);
	c.dispose(v);
	AEDescList l;
	c.getPropertyNames(kOSAModeNull, s, &l);
	CHECK(names(l) == std::vector<std::string>({"Count_Me", "label", "Fresh"}));
	AEDisposeDesc(&l);

	// text item delimiters, a property of AppleScript, by its code
	FourCharCode tidl = code("txdl");
	AEDesc key;
	AECreateDesc(typeProperty, &tidl, 4, &key);
	AEDesc comma = text(",");
	OSAID cv;
	c.coerceFromDesc(&comma, kOSAModeNull, &cv);
	AEDisposeDesc(&comma);
	CHECK_EQ(c.setProperty(kOSAModeNull, s, &key, cv), noErr);
	OSAID joined = compileOK(c, "{1, 2} as text");
	CHECK_EQ(run(c, joined), std::string("\"1,2\""));
	CHECK_EQ(c.getProperty(kOSAModeNull, s, &key, &v), noErr);
	c.display(v, typeUnicodeText, kOSAModeNull, &shown);
	CHECK_EQ(textOfDesc(shown), std::string("\",\""));
	AEDisposeDesc(&shown);
	AEDisposeDesc(&key);

	AEDisposeDesc(&n);
	AEDisposeDesc(&label);
	AEDisposeDesc(&fresh);
	for (OSAID id : {s, b, cv, joined, v}) c.dispose(id);
	// reset the delimiters for the other tests
	OSAID reset = compileOK(c, "set AppleScript's text item delimiters to \"\"");
	run(c, reset);
	c.dispose(reset);
}

static void testHandlers(AppleScriptComponent& c)
{
	OSAID lib = compileOK(c, "property factor : 3\non scale(x)\n\treturn x * factor\nend scale");
	OSAID target = compileOK(c, "property factor : 5\nscale(2)");
	CHECK_EQ(run(c, target), std::string("error: «script» doesn’t understand the “scale” message."));
	AEDesc n = text("Scale");
	OSAID h;
	CHECK_EQ(c.getHandler(kOSAModeNull, lib, &n, &h), noErr);
	AEDesc shown;
	CHECK_EQ(c.display(h, typeUnicodeText, kOSAModeNull, &shown), noErr);
	CHECK_EQ(textOfDesc(shown), std::string("«handler scale»"));
	AEDisposeDesc(&shown);
	// kOSAModeDontDefine refuses a handler the script does not have yet
	CHECK_EQ(c.setHandler(kOSAModeDontDefine, target, &n, h), errOSAScriptError);
	CHECK_EQ(c.setHandler(kOSAModeNull, target, &n, h), noErr);
	// the handler now belongs to the target and sees its properties
	CHECK_EQ(run(c, target), std::string("10"));
	// a compiled script supplies its handler of the given name
	OSAID other = compileOK(c, "on scale(x)\n\treturn -x\nend scale");
	CHECK_EQ(c.setHandler(kOSAModeDontDefine, target, &n, other), noErr);
	CHECK_EQ(run(c, target), std::string("-2"));
	AEDesc missing = text("nothing");
	CHECK_EQ(c.getHandler(kOSAModeNull, lib, &missing, &h), errOSAScriptError);
	AEDisposeDesc(&missing);
	AEDisposeDesc(&n);
	for (OSAID id : {lib, target, h, other}) c.dispose(id);
}

static void testStore(AppleScriptComponent& c)
{
	OSAID s = compileOK(c, "property n : 0\nproperty names : {}\nproperty d : missing value\nglobal g\n"
		"script counter\n\tproperty hits : 0\nend script\n"
		"property alias_of_counter : missing value\n"
		"on hello()\n\treturn \"hi\"\nend hello\n"
		"property h : missing value\n"
		"set n to n + 1\nset end of names to n\nset hits of counter to (hits of counter) + 10\n"
		"set alias_of_counter to counter\nset h to hello\n"
		"try\n\tset g to g + 1\non error\n\tset g to 100\nend try\n"
		"if d is missing value then set d to date \"Saturday, February 3, 2001 at 1:02:03 AM\"\n"
		"return {n, names, hits of counter, g, h(), hits of alias_of_counter, year of d}");
	CHECK_EQ(run(c, s), std::string("{1, {1}, 10, 100, \"hi\", 10, 2001}"));
	AEDesc data;
	CHECK_EQ(c.store(s, typeOSAGenericStorage, kOSAModeNull, &data), noErr);
	CHECK_EQ(data.descriptorType, typeOSAGenericStorage);
	OSAID loaded;
	CHECK_EQ(c.load(&data, kOSAModeNull, &loaded), noErr);
	AEDisposeDesc(&data);
	CHECK_EQ(run(c, loaded), std::string("{2, {1, 2}, 20, 101, \"hi\", 20, 2001}"));
	// the loaded script stores again with its new values
	CHECK_EQ(c.store(loaded, typeWildCard, kOSAModeNull, &data), noErr);
	OSAID again;
	CHECK_EQ(c.load(&data, kOSAModeNull, &again), noErr);
	AEDisposeDesc(&data);
	CHECK_EQ(run(c, again), std::string("{3, {1, 2, 3}, 30, 102, \"hi\", 30, 2001}"));
	AEDesc src;
	CHECK_EQ(c.getSource(again, typeUnicodeText, &src), noErr);
	CHECK(textOfDesc(src).find("property n : 0") == 0);
	AEDisposeDesc(&src);

	// kOSAModePreventGetSource is kept in the stored form
	CHECK_EQ(c.store(again, typeOSAGenericStorage, kOSAModePreventGetSource, &data), noErr);
	OSAID hidden;
	CHECK_EQ(c.load(&data, kOSAModeNull, &hidden), noErr);
	CHECK_EQ(c.getSource(hidden, typeUnicodeText, &src), errOSASourceNotAvailable);
	CHECK_EQ(run(c, hidden), std::string("{4, {1, 2, 3, 4}, 40, 103, \"hi\", 40, 2001}"));

	// damaged data and other storage types
	Size size = AEGetDescDataSize(&data);
	std::string bytes(size_t(size), '\0');
	AEGetDescData(&data, &bytes[0], size);
	AEDisposeDesc(&data);
	bytes[10] = char(0x7f); // a source length far past the end
	AEDesc bad;
	AECreateDesc(typeOSAGenericStorage, bytes.data(), Size(bytes.size()), &bad);
	CHECK_EQ(c.load(&bad, kOSAModeNull, &hidden), errOSACorruptData);
	AEDisposeDesc(&bad);
	CHECK_EQ(c.store(s, code("abcd"), kOSAModeNull, &data), errOSABadStorageType);

	// an augmented context stores all its sources
	OSAID ctx = compileOK(c, "property a : 1", kOSAModeCompileIntoContext);
	compileOK(c, "property b : 2\non sum()\n\treturn a + b\nend sum", kOSAModeCompileIntoContext | kOSAModeAugmentContext, ctx);
	OSAID useCtx = compileOK(c, "set a to 40\nsum()");
	CHECK_EQ(run(c, useCtx, ctx), std::string("42"));
	CHECK_EQ(c.store(ctx, typeOSAGenericStorage, kOSAModeNull, &data), noErr);
	OSAID ctx2;
	CHECK_EQ(c.load(&data, kOSAModeNull, &ctx2), noErr);
	AEDisposeDesc(&data);
	OSAID useCtx2 = compileOK(c, "sum()");
	CHECK_EQ(run(c, useCtx2, ctx2), std::string("42"));
	for (OSAID id : {s, loaded, again, hidden, ctx, useCtx, ctx2, useCtx2}) c.dispose(id);

	// Stored data has an even length: data of odd length before the trailer gets a
	// padding byte and the trailer length 13 (OSAAddStorageType on macOS 26.7.3).
	// Sources of both lengths give both cases.
	for (const char* src : {"return 1", "return 12"}) {
		OSAID id = compileOK(c, src);
		AEDesc stored;
		CHECK_EQ(c.store(id, typeOSAGenericStorage, kOSAModeNull, &stored), noErr);
		std::string bytes(size_t(AEGetDescDataSize(&stored)), '\0');
		AEGetDescData(&stored, &bytes[0], Size(bytes.size()));
		CHECK_EQ(bytes.size() % 2, size_t(0));
		size_t length = uint8_t(bytes[bytes.size() - 5]);
		CHECK(length == 12 || length == 13);
		CHECK_EQ(bytes.compare(bytes.size() - 12, 4, "ascr"), 0);
		if (length == 13) CHECK_EQ(bytes[bytes.size() - 13], '\0');
		OSAID back;
		CHECK_EQ(c.load(&stored, kOSAModeNull, &back), noErr);
		CHECK_EQ(run(c, back), std::string(src + 7));
		AEDisposeDesc(&stored);
		c.dispose(back);
		c.dispose(id);
	}
}

// ---- hook procedures ----

static int activeCalls = 0;
static OSErr countingActive(SRefCon refCon)
{
	activeCalls++;
	return activeCalls >= *static_cast<int*>(refCon) ? OSErr(userCanceledErr) : OSErr(0);
}

extern "C" int aeMemorySendCount;

static int sendCalls = 0;
static OSErr countingSend(const AppleEvent*, AppleEvent* reply, AESendMode, AESendPriority, SInt32, AEIdleUPP, AEFilterUPP, SRefCon refCon)
{
	sendCalls++;
	CHECK(refCon == &sendCalls);
	if (reply) AEInitializeDesc(reply);
	return 0;
}

static OSErr failingCreate(AEEventClass, AEEventID, const AEAddressDesc*, SInt16, SInt32, AppleEvent*, SRefCon)
{
	return -1723; // errAEAccessorNotFound, any error will do
}

static void testHooks(AppleScriptComponent& c)
{
	OSAActiveProcPtr active;
	SRefCon ref;
	c.getActiveProc(&active, &ref);
	CHECK(active == AppleScriptComponent::defaultActiveProc);

	// the active procedure is called while a script runs; an error from it stops
	// the script
	int limit = 5;
	c.setActiveProc(countingActive, &limit);
	c.getActiveProc(&active, &ref);
	CHECK(active == countingActive && ref == &limit);
	OSAID loop = compileOK(c, "set i to 0\nrepeat\n\tset i to i + 1\nend repeat");
	OSAID r;
	CHECK_EQ(c.execute(loop, kOSANullScript, kOSAModeNull, &r), errOSAScriptError);
	AEDesc d;
	c.scriptError(kOSAErrorNumber, typeSInt32, &d);
	CHECK_EQ(int32Of(d), -128);
	AEDisposeDesc(&d);
	CHECK_EQ(activeCalls, 5);
	c.setActiveProc(nullptr, nullptr);
	c.getActiveProc(&active, &ref);
	CHECK(active == AppleScriptComponent::defaultActiveProc && ref == nullptr);
	c.dispose(loop);

	// the send and create procedures default to AESend and AECreateAppleEvent
	OSASendProcPtr send;
	c.getSendProc(&send, &ref);
	CHECK(send == AppleScriptComponent::defaultSendProc);
	AppleEvent ev, reply;
	CHECK_EQ(c.createAppleEvent(code("ascr"), code("gdut"), nullptr, -1, 0, &ev), 0);
	AEDesc cls;
	CHECK_EQ(AEGetAttributeDesc(&ev, code("evcl"), typeWildCard, &cls), 0);
	AEDisposeDesc(&cls);
	int before = aeMemorySendCount;
	CHECK_EQ(c.sendAppleEvent(&ev, &reply, 3, 0, -1), 0);
	CHECK_EQ(aeMemorySendCount, before + 1);
	c.setSendProc(countingSend, &sendCalls);
	CHECK_EQ(c.sendAppleEvent(&ev, &reply, 3, 0, -1), 0);
	CHECK_EQ(sendCalls, 1);
	CHECK_EQ(aeMemorySendCount, before + 1);
	c.setSendProc(nullptr, nullptr);
	c.getSendProc(&send, &ref);
	CHECK(send == AppleScriptComponent::defaultSendProc);
	AEDisposeDesc(&ev);

	c.setCreateProc(failingCreate, nullptr);
	CHECK_EQ(c.createAppleEvent(code("ascr"), code("gdut"), nullptr, -1, 0, &ev), -1723);
	c.setCreateProc(nullptr, nullptr);
	OSACreateAppleEventProcPtr create;
	c.getCreateProc(&create, &ref);
	CHECK(create == AppleScriptComponent::defaultCreateProc);
}

// An Apple event calling the named subroutine without arguments
static AppleEvent subroutineEvent(AppleScriptComponent& c, const char* name)
{
	AppleEvent ev;
	CHECK_EQ(c.createAppleEvent(code("ascr"), code("psbr"), nullptr, -1, 0, &ev), 0);
	AEDesc d = text(name);
	CHECK_EQ(AEPutParamDesc(&ev, code("snam"), &d), 0);
	AEDisposeDesc(&d);
	return ev;
}

static void testEventsCopyAndInfo(AppleScriptComponent& c)
{
	AEDesc source = text("property n : 0\non bump()\nset n to n + 1\nreturn n\nend bump\n");
	OSAID script = kOSANullScript, plain = kOSANullScript, result = kOSANullScript;
	CHECK_EQ(c.compile(&source, kOSAModeCompileIntoContext, &script), noErr);
	CHECK_EQ(c.compile(&source, kOSAModeNull, &plain), noErr);
	AEDisposeDesc(&source);

	AppleEvent ev = subroutineEvent(c, "bump");
	CHECK_EQ(c.executeEvent(&ev, script, kOSAModeNull, &result), noErr);
	CHECK_EQ(c.executeEvent(&ev, plain, kOSAModeNull, &result), errAEEventNotHandled);

	OSAID copy = kOSANullScript;
	CHECK_EQ(c.copyID(script, &copy), noErr);
	CHECK(copy != kOSANullScript && copy != script);
	CHECK_EQ(c.executeEvent(&ev, copy, kOSAModeNull, &result), noErr);
	AEDesc value;
	CHECK_EQ(c.coerceToDesc(result, typeSInt32, kOSAModeNull, &value), noErr);
	CHECK_EQ(int32Of(value), 2);
	AEDisposeDesc(&value);
	OSAID bad = 9999;
	CHECK_EQ(c.copyID(script, &bad), errOSAInvalidID);
	AEDisposeDesc(&ev);

	ev = subroutineEvent(c, "missing");
	CHECK_EQ(c.executeEvent(&ev, script, kOSAModeNull, &result), errAEEventNotHandled);
	AEDisposeDesc(&ev);

	long info = -1;
	CHECK_EQ(c.getScriptInfo(script, kOSAScriptIsTypeScriptContext, &info), noErr);
	CHECK_EQ(info, 1L);
	CHECK_EQ(c.getScriptInfo(plain, kOSAScriptIsTypeCompiledScript, &info), noErr);
	CHECK_EQ(info, 1L);
	CHECK_EQ(c.getScriptInfo(plain, code("zzzz"), &info), errOSABadSelector);
	CHECK_EQ(c.getScriptInfo(9999, kOSACanGetSource, &info), errOSAInvalidID);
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
	testContexts(c);
	testProperties(c);
	testHandlers(c);
	testStore(c);
	testHooks(c);
	testEventsCopyAndInfo(c);
	printf("osa_test: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
