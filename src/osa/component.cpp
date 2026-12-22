// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The OSA calls are described in Apple's Open Scripting Architecture reference:
// script IDs name compiled scripts and script values; a call that fails because of
// the script returns errOSAScriptError, and OSAScriptError then describes the error.

#include "component.h"
#include "aedesc.h"
#include "../core/lexer.h"
#include "../core/runtime.h"
#include "../core/scpt.h"
#include "../core/text.h"
#include "../core/value.h"

namespace as {
namespace osa {

struct AppleScriptComponent::Entry {
	// a compiled script, or a value that a script produced
	std::shared_ptr<Interpreter> interp;
	ScriptP script;
	std::optional<Value> value;
	std::string source;
};

struct AppleScriptComponent::ErrorInfo {
	int number = 0;
	std::string message;
	std::optional<Value> partial, offending, expected;
	bool hasRange = false;
	SInt16 start = 0, end = 0;
};

AppleScriptComponent::AppleScriptComponent(Host* host, LocaleSettings locale) : host_(host), locale_(locale)
{
}

AppleScriptComponent::~AppleScriptComponent() = default;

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

static SInt16 clampOffset(size_t n)
{
	return SInt16(n > 32767 ? 32767 : n);
}

OSAError AppleScriptComponent::compileText(const std::string& source, OSAID* idInOut)
{
	auto e = std::make_shared<Entry>();
	e->interp = std::make_shared<Interpreter>(host_, locale_);
	e->source = source;
	try {
		e->script = e->interp->compile(source);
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
	if (idInOut && *idInOut != kOSANullScript && ids_.count(*idInOut)) {
		// recompiling replaces the script the ID names
		ids_[*idInOut] = e;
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
	return compileText(source, previousAndResultingScriptID);
}

OSAError AppleScriptComponent::execute(OSAID compiledScriptID, OSAID contextID, SInt32 modeFlags, OSAID* resultingScriptValueID)
{
	std::shared_ptr<Entry> e = find(compiledScriptID);
	if (!e || !e->script) return errOSAInvalidID;
	if (resultingScriptValueID) *resultingScriptValueID = kOSANullScript;
	std::optional<Value> r;
	try {
		r = e->interp->execute(e->script);
	} catch (ScriptError& s) {
		error_ = std::make_unique<ErrorInfo>();
		error_->number = s.number;
		error_->message = s.messageText();
		error_->partial = s.partial;
		error_->offending = s.from;
		error_->expected = s.to;
		if (s.hasRange && !s.noRange) {
			error_->hasRange = true;
			error_->start = clampOffset(utf16Length(e->source, s.b));
			error_->end = clampOffset(utf16Length(e->source, s.e));
		}
		return errOSAScriptError;
	}
	if (r && resultingScriptValueID) {
		auto v = std::make_shared<Entry>();
		v->interp = e->interp;
		v->value = *r;
		*resultingScriptValueID = add(v);
	}
	return noErr;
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
	return ids_.erase(scriptID) ? noErr : errOSAInvalidID;
}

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
	e->interp->makeCurrent();
	Value v;
	if (e->value) {
		v = *e->value;
	} else {
		v.type = VT::Script;
		v.script = e->script;
	}
	std::string text = (modeFlags & kOSAModeDisplayForHumans) ? humanForm(v) : sourceForm(v);
	return textDesc(text, desiredType, resultingText);
}

OSAError AppleScriptComponent::getSource(OSAID scriptID, DescType desiredType, AEDesc* resultingSourceData)
{
	std::shared_ptr<Entry> e = find(scriptID);
	if (!e) return errOSAInvalidID;
	if (e->value) {
		e->interp->makeCurrent();
		return textDesc(sourceForm(*e->value), desiredType, resultingSourceData);
	}
	return textDesc(e->source, desiredType, resultingSourceData);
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
	if (selector == kOSAErrorApp) return AECreateDesc(typeNull, nullptr, 0, result);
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

OSAError AppleScriptComponent::coerceFromDesc(const AEDesc* scriptData, SInt32 modeFlags, OSAID* resultingScriptID)
{
	Value v;
	OSAError err = descToValue(scriptData, &v);
	if (err) return err;
	auto e = std::make_shared<Entry>();
	e->interp = std::make_shared<Interpreter>(host_, locale_);
	e->value = v;
	*resultingScriptID = add(e);
	return noErr;
}

OSAError AppleScriptComponent::coerceToDesc(OSAID scriptID, DescType desiredType, SInt32 modeFlags, AEDesc* result)
{
	std::shared_ptr<Entry> e = find(scriptID);
	if (!e) return errOSAInvalidID;
	if (!e->value) return errOSACantCoerce;
	AEDesc d;
	OSAError err = valueToDesc(*e->value, &d);
	if (err) return err;
	if (desiredType == typeWildCard || desiredType == d.descriptorType) {
		*result = d;
		return noErr;
	}
	err = AECoerceDesc(&d, desiredType, result);
	AEDisposeDesc(&d);
	return err;
}

OSAError AppleScriptComponent::load(const AEDesc* scriptData, SInt32 modeFlags, OSAID* resultingScriptID)
{
	std::string text;
	if (textOf(scriptData, &text)) return compileText(text, resultingScriptID);
	if (scriptData->descriptorType != typeOSAGenericStorage) return errOSABadStorageType;
	Size n = AEGetDescDataSize(scriptData);
	std::string bytes(size_t(n > 0 ? n : 0), '\0');
	if (n > 0) AEGetDescData(scriptData, &bytes[0], n);
	if (!isCompiledScript(bytes)) return errOSABadStorageType;
	std::string source;
	try {
		Interpreter formatter(host_, locale_);
		source = formatter.decompile(bytes);
	} catch (ScptError&) {
		return errOSACorruptData;
	}
	if (resultingScriptID) *resultingScriptID = kOSANullScript;
	return compileText(source, resultingScriptID);
}

} // namespace osa
} // namespace as
