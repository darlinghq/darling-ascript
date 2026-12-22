// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The OSA calls are described in Apple's Open Scripting Architecture reference:
// script IDs name compiled scripts and script values; a call that fails because of
// the script returns errOSAScriptError, and OSAScriptError then describes the error.
// docs/PHASES.md lists where the documentation leaves a choice and what we chose.

#include "component.h"
#include "aedesc.h"
#include "store.h"
#include "../core/lexer.h"
#include "../core/parser.h"
#include "../core/runtime.h"
#include "../core/scpt.h"
#include "../core/text.h"
#include "../core/value.h"

#include <set>

namespace as {
namespace osa {

struct AppleScriptComponent::Entry {
	enum Kind { Script, Result, Handler } kind = Script;
	// Script: a compiled script or context, with the sources compiled into it
	ScriptP script;
	std::vector<std::string> sources;
	bool preventGetSource = false;
	// A compiled script came from source or stored data (OSAMakeContext makes a
	// context that is none).  A context keeps its state and takes events: the
	// scripts compiled with kOSAModeCompileIntoContext or kOSAModeAugmentContext,
	// those made by OSAMakeContext and the script objects a script returns.
	bool compiled = false;
	bool context = false;
	// Result: a value that a script produced or that came from a descriptor
	Value value;
	// Handler: a handler of a script
	HandlerDefP handler;
	ScriptP owner;

	Value asValue() const
	{
		Value v;
		if (kind == Result) return value;
		if (kind == Script) {
			v.type = VT::Script;
			v.script = script;
			return v;
		}
		v.type = VT::Handler;
		v.handler = std::make_shared<HandlerValue>();
		v.handler->def = handler;
		v.handler->owner = owner;
		return v;
	}
};

struct AppleScriptComponent::ErrorInfo {
	int number = 0;
	std::string message;
	std::optional<Value> partial, offending, expected;
	bool hasRange = false;
	SInt16 start = 0, end = 0;
	bool fromApplication = false;
};

namespace {

// Identifiers compare without case; the core keys names by their lower-case form.
std::string lower(const std::string& s)
{
	std::u32string u = utf8Decode(s);
	for (auto& c : u) c = simpleLower(c);
	return utf8Encode(u);
}

SInt16 clampOffset(size_t n)
{
	return SInt16(n > 32767 ? 32767 : n);
}

// Adds what a newly compiled script defines to an existing script (a context
// compiled with kOSAModeAugmentContext): new properties with their initial values,
// all handlers (replacing those of the same name), and its top-level statements.
// Properties the script already has keep their current values.
void augment(const ScriptP& old, const ScriptP& add)
{
	auto def = std::make_shared<ScriptDef>(*old->def);
	def->runBody = add->def->runBody;
	def->hasExplicitRun = def->hasExplicitRun || add->def->hasExplicitRun;
	for (auto& h : add->def->handlers) def->handlers[h.first] = h.second;
	for (auto& p : add->def->properties)
		if (!old->props.count(lower(p.first))) def->properties.push_back(p);
	for (auto& sc : add->def->scripts)
		if (!old->props.count(lower(sc.first))) def->scripts.push_back(sc);
	for (auto& n : add->def->order)
		if (!old->props.count(lower(n))) def->order.push_back(n);
	old->def = def;
	for (auto& ln : add->propOrder) {
		if (old->props.count(ln)) continue;
		BoxP b = add->props[ln];
		if (b->defined && b->v.type == VT::Script && b->v.script->lexical == add) b->v.script->lexical = old;
		old->props[ln] = b;
		old->propOrder.push_back(ln);
	}
	for (auto& h : add->handlers) old->handlers[h.first] = h.second;
	old->globals.insert(add->globals.begin(), add->globals.end());
}

} // namespace

AppleScriptComponent::AppleScriptComponent(Host* host, LocaleSettings locale)
	: host_(host), locale_(locale), interp_(new Interpreter(host, locale))
{
	interp_->setActiveHook([this]() { return int(activeProc_(activeRefCon_)); });
}

AppleScriptComponent::~AppleScriptComponent()
{
	std::vector<std::shared_ptr<Entry>> all;
	for (auto& e : ids_) all.push_back(e.second);
	ids_.clear();
	error_.reset();
	release(all);
}

namespace {

// Script objects refer to each other in cycles: a script object a script declares
// points back at it, and a handler stored in a property of its own script points
// at that script.  Shared pointers alone never free them, so when IDs go away the
// component finds the script objects that only those IDs reached and clears their
// links.
struct Marker {
	std::set<const void*> seen;
	std::vector<ScriptP> scripts;

	void script(const ScriptP& s)
	{
		if (!s || !seen.insert(s.get()).second) return;
		scripts.push_back(s);
		for (auto& p : s->props) value(p.second->v);
		for (auto& g : s->globalVars) value(g.second->v);
		script(s->lexical);
		value(s->parent);
	}

	void ref(const std::shared_ptr<RefData>& r)
	{
		if (!r || !seen.insert(r.get()).second) return;
		if (r->box) value(r->box->v);
		ref(r->containerRef);
		value(r->container);
		value(r->key);
		value(r->key2);
	}

	void value(const Value& v)
	{
		switch (v.type) {
			case VT::Script: script(v.script); break;
			case VT::Handler: if (v.handler) script(v.handler->owner); break;
			case VT::List:
				if (seen.insert(v.list.get()).second)
					for (auto& x : v.list->items) value(x);
				break;
			case VT::Record:
				if (seen.insert(v.rec.get()).second)
					for (auto& f : v.rec->fields) value(f.second);
				break;
			case VT::Reference: ref(v.ref); break;
			default: break;
		}
	}
};

} // namespace

void AppleScriptComponent::release(const std::vector<std::shared_ptr<Entry>>& gone)
{
	Marker live;
	live.script(interp_->appleScriptObject());
	live.value(interp_->textItemDelimiters());
	auto markEntry = [](Marker& m, const Entry& e) {
		m.script(e.script);
		m.value(e.value);
		m.script(e.owner);
	};
	for (auto& id : ids_) markEntry(live, *id.second);
	if (error_) {
		for (auto* v : {&error_->partial, &error_->offending, &error_->expected})
			if (*v) live.value(**v);
	}
	Marker dead;
	for (auto& e : gone) markEntry(dead, *e);
	for (auto& s : dead.scripts) {
		if (live.seen.count(s.get())) continue;
		s->props.clear();
		s->propOrder.clear();
		s->globalVars.clear();
		s->handlers.clear();
		s->lexical.reset();
		s->parent = Value();
	}
}

OSAID AppleScriptComponent::add(std::shared_ptr<Entry> e)
{
	OSAID id = nextID_++;
	ids_[id] = std::move(e);
	return id;
}

std::shared_ptr<AppleScriptComponent::Entry> AppleScriptComponent::find(OSAID id) const
{
	auto it = ids_.find(id);
	return it == ids_.end() ? nullptr : it->second;
}

OSAError AppleScriptComponent::notDefined(const std::string& name)
{
	error_ = std::make_unique<ErrorInfo>();
	error_->number = -2753;
	error_->message = "The variable " + name + " is not defined.";
	return errOSAScriptError;
}

// ---- compiling and running ----

std::shared_ptr<AppleScriptComponent::Entry> AppleScriptComponent::compileEntry(const std::string& source)
{
	auto e = std::make_shared<Entry>();
	e->script = interp_->compile(source);
	e->sources.push_back(source);
	e->compiled = true;
	return e;
}

OSAError AppleScriptComponent::compileText(const std::string& source, SInt32 modeFlags, OSAID* idInOut)
{
	std::shared_ptr<Entry> e;
	try {
		e = compileEntry(source);
	} catch (SyntaxError& s) {
		error_ = std::make_unique<ErrorInfo>();
		error_->number = s.number;
		error_->message = s.message;
		if (!s.noRange) {
			error_->hasRange = true;
			error_->start = clampOffset(utf16Length(source, s.begin));
			error_->end = clampOffset(utf16Length(source, s.end));
		}
		return errOSAScriptError;
	}
	if (modeFlags & kOSAModePreventGetSource) e->preventGetSource = true;
	if (modeFlags & (kOSAModeCompileIntoContext | kOSAModeAugmentContext)) e->context = true;
	std::shared_ptr<Entry> old = idInOut && *idInOut != kOSANullScript ? find(*idInOut) : nullptr;
	if (old && old->kind == Entry::Script && (modeFlags & kOSAModeAugmentContext)) {
		augment(old->script, e->script);
		old->sources.push_back(source);
		old->context = true;
		old->preventGetSource = old->preventGetSource || e->preventGetSource;
		return noErr;
	}
	if (old) {
		// recompiling replaces what the ID names
		ids_[*idInOut] = e;
		release({old});
		return noErr;
	}
	OSAID id = add(e);
	if (idInOut) *idInOut = id;
	return noErr;
}

OSAError AppleScriptComponent::compile(const AEDesc* sourceData, SInt32 modeFlags, OSAID* previousAndResultingScriptID)
{
	std::string source;
	if (!sourceData || !textOf(sourceData, &source)) return errOSACantCoerce;
	return compileText(source, modeFlags, previousAndResultingScriptID);
}

OSAID AppleScriptComponent::addValue(const Value& r)
{
	auto v = std::make_shared<Entry>();
	if (r.type == VT::Script) {
		v->script = r.script;
		v->context = true;
	} else if (r.type == VT::Handler) {
		v->kind = Entry::Handler;
		v->handler = r.handler->def;
		v->owner = r.handler->owner;
	} else {
		v->kind = Entry::Result;
		v->value = r;
	}
	return add(v);
}

void AppleScriptComponent::scriptFailed(const ScriptError& s, const Entry* entry)
{
	error_ = std::make_unique<ErrorInfo>();
	error_->number = s.number;
	error_->message = s.messageText();
	error_->partial = s.partial;
	error_->offending = s.from;
	error_->expected = s.to;
	error_->fromApplication = s.fromApplication;
	if (s.hasRange && !s.noRange && entry && !entry->sources.empty()) {
		// ranges refer to the most recently compiled source of the script
		const std::string& src = entry->sources.back();
		error_->hasRange = true;
		error_->start = clampOffset(utf16Length(src, std::min(s.b, src.size())));
		error_->end = clampOffset(utf16Length(src, std::min(s.e, src.size())));
	}
}

OSAError AppleScriptComponent::execute(OSAID compiledScriptID, OSAID contextID, SInt32 modeFlags, OSAID* resultingScriptValueID)
{
	std::shared_ptr<Entry> e = find(compiledScriptID);
	if (!e || e->kind != Entry::Script) return errOSAInvalidID;
	std::shared_ptr<Entry> c;
	if (contextID != kOSANullScript) {
		c = find(contextID);
		if (!c || c->kind != Entry::Script) return errOSAInvalidID;
	}
	if (resultingScriptValueID) *resultingScriptValueID = kOSANullScript;
	// QUIRK: a compiled script that is no context runs its top-level statements
	// only: its run handler is not called, and a script that ends with a
	// definition gives what it defines («handler run»).  Evidence: black-box
	// observation of OSAExecute, OSADoScript and OSACompileExecute on macOS 26.7.3
	// (tier 2).  Test: test_compiled_script in Darling's
	// tests/src/openscripting_events.c.
	RunOptions options;
	options.plain = !e->context && !c;
	std::optional<Value> r;
	OSAError err = noErr;
	try {
		r = interp_->execute(e->script, c ? c->script : nullptr, options);
	} catch (ScriptError& s) {
		scriptFailed(s, e.get());
		err = errOSAScriptError;
	}
	if (!err && r && resultingScriptValueID) *resultingScriptValueID = addValue(*r);
	return err;
}

// ---- Apple events ----

namespace {

// The labels of handler parameters and the keywords that carry them in a
// subroutine event (ASRegistry.h)
const struct { DescType key; const char* label; } kPrepositions[] = {
	{'at  ', "at"}, {'in  ', "in"}, {'from', "from"}, {'for ', "for"}, {'to  ', "to"}, {'thru', "thru"},
	{'thgh', "thru"}, {'by  ', "by"}, {'on  ', "on"}, {'into', "into"}, {'onto', "onto"}, {'btwn', "between"},
	{'agst', "against"}, {'outo', "out of"}, {'isto', "instead of"}, {'asdf', "aside from"}, {'arnd', "around"},
	{'bsid', "beside"}, {'bnth', "beneath"}, {'undr', "under"}, {'over', "over"}, {'abve', "above"},
	{'belw', "below"}, {'aprt', "apart from"}, {'abou', "about"}, {'snce', "since"}, {'till', "until"},
};

std::string codeString(DescType c)
{
	return std::string{char(c >> 24), char(c >> 16), char(c >> 8), char(c)};
}

bool eventAttribute(const AppleEvent* event, AEKeyword key, DescType* code)
{
	AEDesc d;
	AEInitializeDesc(&d);
	if (AEGetAttributeDesc(event, key, typeWildCard, &d) != noErr) return false;
	bool ok = AEGetDescDataSize(&d) == sizeof(*code) && AEGetDescData(&d, code, sizeof(*code)) == noErr;
	AEDisposeDesc(&d);
	return ok;
}

} // namespace

// The direct parameter and the labeled parameters of an event.  A label that is no
// preposition stands for itself («class xxxx»); user labels come in the 'usrf' list
// of labels and values.
OSAError AppleScriptComponent::eventParameters(const AppleEvent* event, std::optional<Value>* direct,
	std::vector<std::pair<std::string, Value>>* labels)
{
	long count = 0;
	OSErr listed = AECountItems(event, &count);
	if (listed != noErr) return listed;
	for (long i = 1; i <= count; i++) {
		AEKeyword key = 0;
		AEDesc d;
		AEInitializeDesc(&d);
		OSErr got = AEGetNthDesc(event, i, typeWildCard, &key, &d);
		if (got != noErr) return got;
		Value v;
		OSAError err = descToValue(&d, &v);
		AEDisposeDesc(&d);
		if (err) return err;
		if (key == keyDirectObject) {
			*direct = v;
		} else if (key == keyASSubroutineName) {
			continue;
		} else if (key == keyASUserRecordFields) {
			if (v.type != VT::List) continue;
			for (size_t k = 0; k + 1 < v.list->items.size(); k += 2)
				if (v.list->items[k].type == VT::Text)
					labels->push_back({"given:" + v.list->items[k].str(), v.list->items[k + 1]});
		} else {
			std::string label = "given:«class " + codeString(key) + "»";
			for (auto& p : kPrepositions)
				if (p.key == key) label = p.label;
			labels->push_back({label, v});
		}
	}
	return noErr;
}

// A run event runs the context's run handler; a subroutine event calls the handler
// it names; other events call the handler for them ("on open", «event xxxxyyyy»).
// Anything that is not a script context has no handlers.
OSAError AppleScriptComponent::executeEvent(const AppleEvent* event, OSAID contextID, SInt32 modeFlags, OSAID* resultingScriptValueID)
{
	if (resultingScriptValueID) *resultingScriptValueID = kOSANullScript;
	if (!event) return errAEEventNotHandled;
	std::shared_ptr<Entry> c;
	if (contextID != kOSANullScript) {
		c = find(contextID);
		if (!c) return errOSAInvalidID;
		if (c->kind != Entry::Script || !c->context) c = nullptr;
	}
	DescType eventClass = 0, eventID = 0;
	if (!eventAttribute(event, keyEventClassAttr, &eventClass) || !eventAttribute(event, keyEventIDAttr, &eventID))
		return errAEEventNotHandled;

	std::string handler;
	bool run = eventClass == kCoreEventClass && eventID == kAEOpenApplication;
	if (eventClass == kASAppleScriptSuite && eventID == kASSubroutineEvent) {
		AEDesc name;
		AEInitializeDesc(&name);
		OSErr got = AEGetParamDesc(event, keyASSubroutineName, typeWildCard, &name);
		if (got != noErr) return got;
		bool text = textOf(&name, &handler);
		AEDisposeDesc(&name);
		if (!text) return errAEWrongDataType;
		handler = lower(handler);
	} else if (eventClass == kCoreEventClass && eventID == kAEOpenDocuments) {
		handler = "open";
	} else if (eventClass == kCoreEventClass && eventID == kAEQuitApplication) {
		handler = "quit";
	} else if (eventClass == kCoreEventClass && eventID == kAEReopenApplication) {
		handler = "reopen";
	} else if (eventClass == 'misc' && eventID == 'idle') {
		handler = "idle";
	} else if (!run) {
		handler = eventHandlerKey(codeString(eventClass) + codeString(eventID));
	}

	if (!c) return run ? noErr : errAEEventNotHandled;
	if (!run && !interp_->hasHandler(c->script, handler)) return errAEEventNotHandled;

	std::optional<Value> direct;
	std::vector<std::pair<std::string, Value>> labels;
	OSAError err = eventParameters(event, &direct, &labels);
	if (err) return err;

	std::optional<Value> r;
	try {
		if (run) {
			RunOptions options;
			options.argument = direct ? *direct : Value::constant(fcc("cura"));
			r = interp_->execute(c->script, nullptr, options);
		} else {
			r = interp_->callForEvent(c->script, handler, direct, labels);
		}
	} catch (ScriptError& s) {
		scriptFailed(s, c.get());
		err = errOSAScriptError;
	}
	if (!err && r && resultingScriptValueID) *resultingScriptValueID = addValue(*r);
	return err;
}

// OSAExecuteEvent with the outcome put into a reply event: the result as its direct
// parameter, or the number and message of a script error
OSAError AppleScriptComponent::doEvent(const AppleEvent* event, OSAID contextID, SInt32 modeFlags, AppleEvent* reply)
{
	if (!reply) return paramErr;
	AEDesc nobody;
	AEInitializeDesc(&nobody);
	AEInitializeDesc(reply);
	OSErr made = AECreateAppleEvent(kCoreEventClass, kAEAnswer, &nobody, kAutoGenerateReturnID, kAnyTransactionID, reply);
	if (made != noErr) return made;

	OSAID value = kOSANullScript;
	OSAError err = executeEvent(event, contextID, modeFlags, &value);
	if (err == noErr) {
		AEDesc result;
		AEInitializeDesc(&result);
		if (value != kOSANullScript)
			err = coerceToDesc(value, typeWildCard, modeFlags, &result);
		else
			err = AECreateDesc(typeNull, nullptr, 0, &result);
		if (!err) err = AEPutParamDesc(reply, keyDirectObject, &result);
		AEDisposeDesc(&result);
		dispose(value);
	} else if (err == errOSAScriptError && error_) {
		SInt32 number = error_->number;
		AEDesc d;
		if (AECreateDesc(typeSInt32, &number, sizeof number, &d) == noErr) {
			AEPutParamDesc(reply, keyErrorNumber, &d);
			AEDisposeDesc(&d);
		}
		if (makeTextDesc(error_->message, typeUnicodeText, &d) == noErr) {
			AEPutParamDesc(reply, keyErrorString, &d);
			AEDisposeDesc(&d);
		}
	}
	return err;
}

OSAError AppleScriptComponent::compileExecute(const AEDesc* sourceData, OSAID contextID, SInt32 modeFlags, OSAID* resultingScriptValueID)
{
	OSAID script = kOSANullScript;
	OSAError err = compile(sourceData, modeFlags, &script);
	if (err) return err;
	err = execute(script, contextID, modeFlags, resultingScriptValueID);
	dispose(script);
	return err;
}

OSAError AppleScriptComponent::dispose(OSAID scriptID)
{
	if (scriptID == kOSANullScript) return noErr;
	auto it = ids_.find(scriptID);
	if (it == ids_.end()) return errOSAInvalidID;
	std::shared_ptr<Entry> e = it->second;
	ids_.erase(it);
	release({e});
	return noErr;
}

OSAError AppleScriptComponent::makeContext(const AEDesc* contextName, OSAID parentContext, OSAID* resultingContextID)
{
	std::string name;
	if (contextName && contextName->descriptorType != typeNull && !textOf(contextName, &name)) return errOSACantCoerce;
	ScriptP parent;
	if (parentContext != kOSANullScript) {
		std::shared_ptr<Entry> p = find(parentContext);
		if (!p || p->kind != Entry::Script) return errOSAInvalidID;
		parent = p->script;
	}
	auto e = std::make_shared<Entry>();
	e->script = interp_->makeEmptyScript(name, parent);
	e->sources.push_back("");
	e->context = true;
	*resultingContextID = add(e);
	return noErr;
}

// QUIRK: the new ID names the same script as the old one, so both see a change to
// its properties.  The documentation speaks of a copy.  Evidence: black-box
// observation on macOS 26.7.3 (tier 2): a handler that counts in a property goes
// on counting through either ID.  Test: test_copy_and_info in Darling's
// tests/src/openscripting_events.c.
OSAError AppleScriptComponent::copyID(OSAID fromID, OSAID* toID)
{
	if (!toID) return paramErr;
	std::shared_ptr<Entry> e = find(fromID);
	if (!e) return errOSAInvalidID;
	std::shared_ptr<Entry> old;
	if (*toID != kOSANullScript) {
		old = find(*toID);
		if (!old) return errOSAInvalidID;
	}
	auto c = std::make_shared<Entry>(*e);
	if (old) {
		ids_[*toID] = c;
		release({old});
	} else {
		*toID = add(c);
	}
	return noErr;
}

OSAError AppleScriptComponent::getScriptInfo(OSAID scriptID, OSType selector, long* result)
{
	std::shared_ptr<Entry> e = find(scriptID);
	if (!e) return errOSAInvalidID;
	if (!result) return paramErr;
	bool script = e->kind == Entry::Script;
	switch (selector) {
		// QUIRK: every script context compiled from source or loaded reads as
		// modified, also right after compiling or storing it; compiled scripts
		// and contexts made by OSAMakeContext never do, and setting the value
		// changes nothing.  The documentation gives the meaning of the selector
		// only.  Evidence: black-box observation on macOS 26.7.3 (tier 2).
		// Test: test_copy_and_info in Darling's tests/src/openscripting_events.c.
		case kOSAScriptIsModified:
			*result = script && e->compiled && e->context;
			return noErr;
		case kOSAScriptIsTypeCompiledScript:
			*result = script && e->compiled;
			return noErr;
		case kOSAScriptIsTypeScriptValue:
			*result = 1;
			return noErr;
		case kOSAScriptIsTypeScriptContext:
			*result = script && e->context;
			return noErr;
		case kOSACanGetSource:
			*result = script && e->compiled && !e->preventGetSource;
			return noErr;
		case kOSAScriptBestType: {
			DescType best = typeScript;
			if (e->kind == Entry::Result) {
				AEDesc d;
				AEInitializeDesc(&d);
				best = valueToDesc(e->value, &d) == noErr ? d.descriptorType : typeWildCard;
				AEDisposeDesc(&d);
			}
			*result = long(best);
			return noErr;
		}
	}
	return errOSABadSelector;
}

OSAError AppleScriptComponent::setScriptInfo(OSAID scriptID, OSType selector, long value)
{
	if (!find(scriptID)) return errOSAInvalidID;
	// only the modification state can be set, and see above
	return selector == kOSAScriptIsModified ? noErr : errOSABadSelector;
}

// ---- results and errors ----

OSAError AppleScriptComponent::textDesc(const std::string& utf8, DescType desiredType, AEDesc* result)
{
	if (desiredType == typeWildCard || desiredType == typeUnicodeText || desiredType == typeUTF8Text || desiredType == typeChar)
		return makeTextDesc(utf8, desiredType == typeWildCard ? typeUnicodeText : desiredType, result);
	AEDesc t;
	OSAError err = makeTextDesc(utf8, typeUnicodeText, &t);
	if (err) return err;
	err = AECoerceDesc(&t, desiredType, result);
	AEDisposeDesc(&t);
	return err;
}

OSAError AppleScriptComponent::display(OSAID scriptValueID, DescType desiredType, SInt32 modeFlags, AEDesc* resultingText)
{
	std::shared_ptr<Entry> e = find(scriptValueID);
	if (!e) return errOSAInvalidID;
	interp_->makeCurrent();
	Value v = e->asValue();
	std::string text = (modeFlags & kOSAModeDisplayForHumans) ? humanForm(v) : sourceForm(v);
	return textDesc(text, desiredType, resultingText);
}

OSAError AppleScriptComponent::getSource(OSAID scriptID, DescType desiredType, AEDesc* resultingSourceData)
{
	std::shared_ptr<Entry> e = find(scriptID);
	if (!e) return errOSAInvalidID;
	if (e->kind == Entry::Result) {
		interp_->makeCurrent();
		return textDesc(sourceForm(e->value), desiredType, resultingSourceData);
	}
	if (e->kind != Entry::Script || e->preventGetSource || e->sources.empty()) return errOSASourceNotAvailable;
	std::string src;
	for (size_t k = 0; k < e->sources.size(); k++) {
		if (k) src += "\n";
		src += e->sources[k];
	}
	return textDesc(src, desiredType, resultingSourceData);
}

OSAError AppleScriptComponent::scriptError(OSType selector, DescType desiredType, AEDesc* result)
{
	ErrorInfo none;
	const ErrorInfo& e = error_ ? *error_ : none;
	auto valueOrNull = [&](const std::optional<Value>& v) -> OSAError {
		if (!v) return AECreateDesc(typeNull, nullptr, 0, result);
		return valueToDesc(*v, result);
	};
	if (selector == kOSAErrorNumber) {
		SInt32 n = e.number;
		return AECreateDesc(typeSInt32, &n, sizeof n, result);
	}
	if (selector == kOSAErrorMessage || selector == kOSAErrorBriefMessage)
		return textDesc(e.message, desiredType, result);
	if (selector == kOSAErrorPartialResult) return valueOrNull(e.partial);
	if (selector == kOSAErrorOffendingObject) return valueOrNull(e.offending);
	if (selector == kOSAErrorExpectedType) return valueOrNull(e.expected);
	if (selector == kOSAErrorApp) {
		if (!e.fromApplication) return AECreateDesc(typeNull, nullptr, 0, result);
		// the current process, as a process serial number (kCurrentProcess)
		const UInt32 psn[2] = {0, 2};
		return AECreateDesc(typeProcessSerialNumber, psn, sizeof psn, result);
	}
	if (selector == kOSAErrorRange) {
		OSAError err = AECreateList(nullptr, 0, true, result);
		if (err) return err;
		AEDesc start, end;
		AECreateDesc(typeSInt16, &e.start, sizeof e.start, &start);
		AECreateDesc(typeSInt16, &e.end, sizeof e.end, &end);
		err = AEPutParamDesc(result, keyOSASourceStart, &start);
		if (!err) err = AEPutParamDesc(result, keyOSASourceEnd, &end);
		AEDisposeDesc(&start);
		AEDisposeDesc(&end);
		if (err) { AEDisposeDesc(result); return err; }
		result->descriptorType = typeOSAErrorRange;
		return noErr;
	}
	return errOSABadSelector;
}

// ---- script values and descriptors ----

OSAError AppleScriptComponent::coerceFromDesc(const AEDesc* scriptData, SInt32 modeFlags, OSAID* resultingScriptID)
{
	Value v;
	OSAError err = descToValue(scriptData, &v);
	if (err) return err;
	auto e = std::make_shared<Entry>();
	e->kind = Entry::Result;
	e->value = v;
	*resultingScriptID = add(e);
	return noErr;
}

OSAError AppleScriptComponent::coerceToDesc(OSAID scriptID, DescType desiredType, SInt32 modeFlags, AEDesc* result)
{
	std::shared_ptr<Entry> e = find(scriptID);
	if (!e) return errOSAInvalidID;
	// a script or script object; it has no data of its own in this form
	if (e->kind == Entry::Script) return AECreateDesc(typeScript, nullptr, 0, result);
	if (e->kind != Entry::Result) return errOSACantCoerce;
	AEDesc d;
	OSAError err = valueToDesc(e->value, &d);
	if (err) return err;
	if (desiredType == typeWildCard || desiredType == d.descriptorType) {
		*result = d;
		return noErr;
	}
	err = AECoerceDesc(&d, desiredType, result);
	AEDisposeDesc(&d);
	return err;
}

// ---- properties and handlers ----

// A variable or handler name: text for names the script defines, or a type,
// property or enumerated descriptor holding the four-character code of a
// predefined property.
OSAError AppleScriptComponent::nameOf(const AEDesc* desc, std::string* name, FourCharCode* code)
{
	*code = 0;
	name->clear();
	if (!desc) return errAEWrongDataType;
	if (textOf(desc, name)) return name->empty() ? errAEWrongDataType : noErr;
	if ((desc->descriptorType == typeType || desc->descriptorType == typeProperty || desc->descriptorType == typeEnumerated)
		&& AEGetDescDataSize(desc) == 4) {
		AEGetDescData(desc, code, 4);
		return noErr;
	}
	return errAEWrongDataType;
}

namespace {

// The box of a property or global variable, looked up along the inheritance chain.
BoxP findVariable(const ScriptP& s, const std::string& ln)
{
	for (ScriptP x = s; x; ) {
		auto p = x->props.find(ln);
		if (p != x->props.end()) return p->second;
		auto g = x->globalVars.find(ln);
		if (g != x->globalVars.end()) return g->second;
		if (x->parent.type != VT::Script) break;
		x = x->parent.script;
	}
	return nullptr;
}

std::string displayName(const ScriptP& s, const std::string& ln)
{
	if (s->def)
		for (auto& n : s->def->order)
			if (lower(n) == ln) return n;
	return ln;
}

} // namespace

OSAError AppleScriptComponent::getProperty(SInt32 modeFlags, OSAID scriptValueID, const AEDesc* variableName, OSAID* resultingScriptValueID)
{
	std::shared_ptr<Entry> e = find(scriptValueID);
	if (!e || e->kind != Entry::Script) return errOSAInvalidID;
	std::string name;
	FourCharCode code;
	OSAError err = nameOf(variableName, &name, &code);
	if (err) return err;
	Value v;
	if (code == pTextItemDelimiters) {
		v = interp_->textItemDelimiters();
	} else if (code == pName) {
		v = Value::text(e->script->name);
	} else if (code) {
		return notDefined("«property " + std::string{char(code >> 24), char(code >> 16), char(code >> 8), char(code)} + "»");
	} else {
		BoxP b = findVariable(e->script, lower(name));
		if (!b || !b->defined) return notDefined(name);
		v = b->v;
	}
	auto r = std::make_shared<Entry>();
	if (v.type == VT::Script) {
		r->script = v.script;
	} else if (v.type == VT::Handler) {
		r->kind = Entry::Handler;
		r->handler = v.handler->def;
		r->owner = v.handler->owner;
	} else {
		r->kind = Entry::Result;
		r->value = v;
	}
	*resultingScriptValueID = add(r);
	return noErr;
}

OSAError AppleScriptComponent::setProperty(SInt32 modeFlags, OSAID scriptID, const AEDesc* variableName, OSAID scriptValueID)
{
	std::shared_ptr<Entry> e = find(scriptID);
	std::shared_ptr<Entry> val = find(scriptValueID);
	if (!e || e->kind != Entry::Script || !val) return errOSAInvalidID;
	std::string name;
	FourCharCode code;
	OSAError err = nameOf(variableName, &name, &code);
	if (err) return err;
	Value v = val->asValue();
	if (code == pTextItemDelimiters) {
		interp_->setTextItemDelimiters(v);
		return noErr;
	}
	if (code) return errOSABadSelector;
	std::string ln = lower(name);
	BoxP b = findVariable(e->script, ln);
	if (!b) {
		if (modeFlags & kOSAModeDontDefine) return notDefined(name);
		b = std::make_shared<Box>();
		e->script->props[ln] = b;
		e->script->propOrder.push_back(ln);
		if (e->script->def) {
			auto def = std::make_shared<ScriptDef>(*e->script->def);
			def->order.push_back(name);
			e->script->def = def;
		}
	}
	b->v = v;
	b->defined = true;
	return noErr;
}

OSAError AppleScriptComponent::getPropertyNames(SInt32 modeFlags, OSAID scriptID, AEDescList* resultingPropertyNames)
{
	std::shared_ptr<Entry> e = find(scriptID);
	if (!e || e->kind != Entry::Script) return errOSAInvalidID;
	OSAError err = AECreateList(nullptr, 0, false, resultingPropertyNames);
	if (err) return err;
	std::vector<std::string> names;
	for (auto& ln : e->script->propOrder) names.push_back(displayName(e->script, ln));
	for (auto& g : e->script->globalVars)
		if (g.second->defined) names.push_back(g.first);
	for (auto& n : names) {
		AEDesc d;
		err = makeTextDesc(n, typeUnicodeText, &d);
		if (!err) { err = AEPutDesc(resultingPropertyNames, 0, &d); AEDisposeDesc(&d); }
		if (err) { AEDisposeDesc(resultingPropertyNames); return err; }
	}
	return noErr;
}

OSAError AppleScriptComponent::getHandler(SInt32 modeFlags, OSAID scriptID, const AEDesc* handlerName, OSAID* resultingCompiledScriptID)
{
	std::shared_ptr<Entry> e = find(scriptID);
	if (!e || e->kind != Entry::Script) return errOSAInvalidID;
	std::string name;
	FourCharCode code;
	OSAError err = nameOf(handlerName, &name, &code);
	if (err) return err;
	if (code) return errOSABadSelector;
	std::string ln = lower(name);
	for (ScriptP x = e->script; x; ) {
		auto h = x->handlers.find(ln);
		if (h != x->handlers.end()) {
			auto r = std::make_shared<Entry>();
			r->kind = Entry::Handler;
			r->handler = h->second;
			r->owner = x;
			*resultingCompiledScriptID = add(r);
			return noErr;
		}
		if (x->parent.type != VT::Script) break;
		x = x->parent.script;
	}
	return notDefined(name);
}

OSAError AppleScriptComponent::setHandler(SInt32 modeFlags, OSAID scriptID, const AEDesc* handlerName, OSAID compiledScriptID)
{
	std::shared_ptr<Entry> e = find(scriptID);
	std::shared_ptr<Entry> src = find(compiledScriptID);
	if (!e || e->kind != Entry::Script || !src) return errOSAInvalidID;
	std::string name;
	FourCharCode code;
	OSAError err = nameOf(handlerName, &name, &code);
	if (err) return err;
	if (code) return errOSABadSelector;
	std::string ln = lower(name);
	HandlerDefP h;
	if (src->kind == Entry::Handler) {
		h = src->handler;
	} else if (src->kind == Entry::Script) {
		// a compiled script supplies its handler of that name
		auto it = src->script->handlers.find(ln);
		if (it != src->script->handlers.end()) h = it->second;
	}
	if (!h) return notDefined(name);
	if ((modeFlags & kOSAModeDontDefine) && !e->script->handlers.count(ln)) return notDefined(name);
	e->script->handlers[ln] = h;
	return noErr;
}

OSAError AppleScriptComponent::getHandlerNames(SInt32 modeFlags, OSAID scriptID, AEDescList* resultingHandlerNames)
{
	std::shared_ptr<Entry> e = find(scriptID);
	if (!e || e->kind != Entry::Script) return errOSAInvalidID;
	OSAError err = AECreateList(nullptr, 0, false, resultingHandlerNames);
	if (err) return err;
	for (auto& h : e->script->handlers) {
		AEDesc d;
		err = makeTextDesc(h.second->name.empty() ? h.first : h.second->name, typeUnicodeText, &d);
		if (!err) { err = AEPutDesc(resultingHandlerNames, 0, &d); AEDisposeDesc(&d); }
		if (err) { AEDisposeDesc(resultingHandlerNames); return err; }
	}
	return noErr;
}

// ---- stored scripts ----

OSAError AppleScriptComponent::loadEntry(const std::string& bytes, std::shared_ptr<Entry>* out)
{
	std::vector<std::string> sources;
	SavedState state;
	bool preventGetSource = false;
	bool context = true;
	if (isStoredScript(bytes)) {
		StoredScript s;
		if (!decodeStoredScript(bytes, &s)) return errOSACorruptData;
		sources = s.sources;
		state = s.state;
		preventGetSource = (s.flags & StoredScript::PreventGetSource) != 0;
		context = (s.flags & StoredScript::NotContext) == 0;
	} else if (isCompiledScript(bytes)) {
		try {
			interp_->makeCurrent();
			sources.push_back(interp_->decompile(bytes));
			readScriptState(bytes, &state);
		} catch (ScptError&) {
			return errOSACorruptData;
		}
	} else {
		return errOSABadStorageType;
	}
	std::shared_ptr<Entry> e;
	try {
		e = compileEntry(sources[0]);
		for (size_t k = 1; k < sources.size(); k++) {
			std::shared_ptr<Entry> more = compileEntry(sources[k]);
			augment(e->script, more->script);
			e->sources.push_back(sources[k]);
		}
	} catch (SyntaxError& s) {
		error_ = std::make_unique<ErrorInfo>();
		error_->number = s.number;
		error_->message = s.message;
		return errOSAScriptError;
	}
	interp_->restoreState(e->script, state);
	e->preventGetSource = preventGetSource;
	e->context = context;
	*out = e;
	return noErr;
}

OSAError AppleScriptComponent::load(const AEDesc* scriptData, SInt32 modeFlags, OSAID* resultingScriptID)
{
	std::string text;
	if (textOf(scriptData, &text)) {
		if (resultingScriptID) *resultingScriptID = kOSANullScript;
		return compileText(text, modeFlags, resultingScriptID);
	}
	if (scriptData->descriptorType != typeOSAGenericStorage) return errOSABadStorageType;
	Size n = AEGetDescDataSize(scriptData);
	std::string bytes(size_t(n > 0 ? n : 0), '\0');
	if (n > 0) AEGetDescData(scriptData, &bytes[0], n);
	std::shared_ptr<Entry> e;
	OSAError err = loadEntry(bytes, &e);
	if (err) return err;
	if (modeFlags & kOSAModePreventGetSource) e->preventGetSource = true;
	*resultingScriptID = add(e);
	return noErr;
}

OSAError AppleScriptComponent::store(OSAID scriptID, DescType desiredType, SInt32 modeFlags, AEDesc* resultingScriptData)
{
	std::shared_ptr<Entry> e = find(scriptID);
	if (!e) return errOSAInvalidID;
	if (desiredType != typeOSAGenericStorage && desiredType != typeWildCard) return errOSABadStorageType;
	if (e->kind != Entry::Script || e->sources.empty()) return errOSABadStorageType;
	StoredScript s;
	s.sources = e->sources;
	if (e->preventGetSource || (modeFlags & kOSAModePreventGetSource)) s.flags |= StoredScript::PreventGetSource;
	if (!e->context) s.flags |= StoredScript::NotContext;
	s.state = interp_->saveState(e->script);
	std::string bytes = encodeStoredScript(s);
	return AECreateDesc(typeOSAGenericStorage, bytes.data(), Size(bytes.size()), resultingScriptData);
}

// ---- hook procedures ----

OSErr AppleScriptComponent::defaultActiveProc(SRefCon)
{
	return 0;
}

OSErr AppleScriptComponent::defaultSendProc(const AppleEvent* event, AppleEvent* reply, AESendMode sendMode,
	AESendPriority sendPriority, SInt32 timeOutInTicks, AEIdleUPP idleProc, AEFilterUPP filterProc, SRefCon)
{
	return AESend(event, reply, sendMode, sendPriority, timeOutInTicks, idleProc, filterProc);
}

OSErr AppleScriptComponent::defaultCreateProc(AEEventClass eventClass, AEEventID eventID, const AEAddressDesc* target,
	SInt16 returnID, SInt32 transactionID, AppleEvent* result, SRefCon)
{
	return AECreateAppleEvent(eventClass, eventID, target, returnID, transactionID, result);
}

OSAError AppleScriptComponent::setActiveProc(OSAActiveProcPtr activeProc, SRefCon refCon)
{
	activeProc_ = activeProc ? activeProc : defaultActiveProc;
	activeRefCon_ = activeProc ? refCon : SRefCon();
	return noErr;
}

OSAError AppleScriptComponent::getActiveProc(OSAActiveProcPtr* activeProc, SRefCon* refCon)
{
	if (activeProc) *activeProc = activeProc_;
	if (refCon) *refCon = activeRefCon_;
	return noErr;
}

OSAError AppleScriptComponent::setSendProc(OSASendProcPtr sendProc, SRefCon refCon)
{
	sendProc_ = sendProc ? sendProc : defaultSendProc;
	sendRefCon_ = sendProc ? refCon : SRefCon();
	return noErr;
}

OSAError AppleScriptComponent::getSendProc(OSASendProcPtr* sendProc, SRefCon* refCon)
{
	if (sendProc) *sendProc = sendProc_;
	if (refCon) *refCon = sendRefCon_;
	return noErr;
}

OSAError AppleScriptComponent::setCreateProc(OSACreateAppleEventProcPtr createProc, SRefCon refCon)
{
	createProc_ = createProc ? createProc : defaultCreateProc;
	createRefCon_ = createProc ? refCon : SRefCon();
	return noErr;
}

OSAError AppleScriptComponent::getCreateProc(OSACreateAppleEventProcPtr* createProc, SRefCon* refCon)
{
	if (createProc) *createProc = createProc_;
	if (refCon) *refCon = createRefCon_;
	return noErr;
}

OSErr AppleScriptComponent::createAppleEvent(AEEventClass eventClass, AEEventID eventID, const AEAddressDesc* target,
	SInt16 returnID, SInt32 transactionID, AppleEvent* result)
{
	return createProc_(eventClass, eventID, target, returnID, transactionID, result, createRefCon_);
}

OSErr AppleScriptComponent::sendAppleEvent(const AppleEvent* event, AppleEvent* reply, AESendMode sendMode,
	AESendPriority sendPriority, SInt32 timeOutInTicks)
{
	return sendProc_(event, reply, sendMode, sendPriority, timeOutInTicks, nullptr, nullptr, sendRefCon_);
}

} // namespace osa
} // namespace as
