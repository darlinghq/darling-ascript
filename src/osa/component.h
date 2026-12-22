// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The AppleScript scripting component: the OSA calls of Apple's Open Scripting
// Architecture reference, implemented on the language core.  Each method has the
// meaning and the parameters of the OSA function of the same name, minus the
// component instance.  Inside Darling a Component Manager dispatcher calls them.
//
// One object is one component instance.  Its script IDs name compiled scripts
// (which also serve as contexts), script values and handlers.  All of them share one
// interpreter, so AppleScript's own properties such as text item delimiters belong
// to the instance.

#ifndef AS_OSA_COMPONENT_H
#define AS_OSA_COMPONENT_H

#include "osa.h"
#include "../core/host.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace as {

class Interpreter;
struct ScriptError;
struct Value;

namespace osa {

class AppleScriptComponent {
public:
	AppleScriptComponent(Host* host, LocaleSettings locale);
	~AppleScriptComponent();

	// compiling and running
	OSAError compile(const AEDesc* sourceData, SInt32 modeFlags, OSAID* previousAndResultingScriptID);
	OSAError execute(OSAID compiledScriptID, OSAID contextID, SInt32 modeFlags, OSAID* resultingScriptValueID);
	OSAError compileExecute(const AEDesc* sourceData, OSAID contextID, SInt32 modeFlags, OSAID* resultingScriptValueID);
	OSAError dispose(OSAID scriptID);
	OSAError makeContext(const AEDesc* contextName, OSAID parentContext, OSAID* resultingContextID);
	OSAError copyID(OSAID fromID, OSAID* toID);
	OSAError getScriptInfo(OSAID scriptID, OSType selector, long* result);
	OSAError setScriptInfo(OSAID scriptID, OSType selector, long value);

	// Apple events sent to a script context
	OSAError executeEvent(const AppleEvent* event, OSAID contextID, SInt32 modeFlags, OSAID* resultingScriptValueID);
	OSAError doEvent(const AppleEvent* event, OSAID contextID, SInt32 modeFlags, AppleEvent* reply);

	// results and errors
	OSAError display(OSAID scriptValueID, DescType desiredType, SInt32 modeFlags, AEDesc* resultingText);
	OSAError scriptError(OSType selector, DescType desiredType, AEDesc* resultingErrorDescription);
	OSAError getSource(OSAID scriptID, DescType desiredType, AEDesc* resultingSourceData);

	// script values and descriptors
	OSAError coerceFromDesc(const AEDesc* scriptData, SInt32 modeFlags, OSAID* resultingScriptID);
	OSAError coerceToDesc(OSAID scriptID, DescType desiredType, SInt32 modeFlags, AEDesc* result);

	// properties and handlers of scripts
	OSAError getProperty(SInt32 modeFlags, OSAID scriptValueID, const AEDesc* variableName, OSAID* resultingScriptValueID);
	OSAError setProperty(SInt32 modeFlags, OSAID scriptID, const AEDesc* variableName, OSAID scriptValueID);
	OSAError getPropertyNames(SInt32 modeFlags, OSAID scriptID, AEDescList* resultingPropertyNames);
	OSAError getHandler(SInt32 modeFlags, OSAID scriptID, const AEDesc* handlerName, OSAID* resultingCompiledScriptID);
	OSAError setHandler(SInt32 modeFlags, OSAID scriptID, const AEDesc* handlerName, OSAID compiledScriptID);
	OSAError getHandlerNames(SInt32 modeFlags, OSAID scriptID, AEDescList* resultingHandlerNames);

	// stored scripts: our stored form (docs/STORE.md), compiled script data (.scpt)
	// or source text
	OSAError load(const AEDesc* scriptData, SInt32 modeFlags, OSAID* resultingScriptID);
	OSAError store(OSAID scriptID, DescType desiredType, SInt32 modeFlags, AEDesc* resultingScriptData);

	// hook procedures; passing a null procedure restores the default
	OSAError setActiveProc(OSAActiveProcPtr activeProc, SRefCon refCon);
	OSAError getActiveProc(OSAActiveProcPtr* activeProc, SRefCon* refCon);
	OSAError setSendProc(OSASendProcPtr sendProc, SRefCon refCon);
	OSAError getSendProc(OSASendProcPtr* sendProc, SRefCon* refCon);
	OSAError setCreateProc(OSACreateAppleEventProcPtr createProc, SRefCon refCon);
	OSAError getCreateProc(OSACreateAppleEventProcPtr* createProc, SRefCon* refCon);

	// The component creates and sends every Apple event of a script through these,
	// which call the create and send procedures.
	OSErr createAppleEvent(AEEventClass eventClass, AEEventID eventID, const AEAddressDesc* target,
		SInt16 returnID, SInt32 transactionID, AppleEvent* result);
	OSErr sendAppleEvent(const AppleEvent* event, AppleEvent* reply, AESendMode sendMode,
		AESendPriority sendPriority, SInt32 timeOutInTicks);

	// The defaults: the active procedure does nothing (the Darling side may add
	// user cancellation), the send and create procedures call AESend and
	// AECreateAppleEvent.
	static OSErr defaultActiveProc(SRefCon refCon);
	static OSErr defaultSendProc(const AppleEvent* event, AppleEvent* reply, AESendMode sendMode,
		AESendPriority sendPriority, SInt32 timeOutInTicks, AEIdleUPP idleProc, AEFilterUPP filterProc, SRefCon refCon);
	static OSErr defaultCreateProc(AEEventClass eventClass, AEEventID eventID, const AEAddressDesc* target,
		SInt16 returnID, SInt32 transactionID, AppleEvent* result, SRefCon refCon);

private:
	struct Entry;
	struct ErrorInfo;

	Host* host_;
	LocaleSettings locale_;
	std::unique_ptr<Interpreter> interp_;
	std::map<OSAID, std::shared_ptr<Entry>> ids_;
	OSAID nextID_ = 1;
	std::unique_ptr<ErrorInfo> error_;
	OSAActiveProcPtr activeProc_ = defaultActiveProc;
	SRefCon activeRefCon_ = SRefCon();
	OSASendProcPtr sendProc_ = defaultSendProc;
	SRefCon sendRefCon_ = SRefCon();
	OSACreateAppleEventProcPtr createProc_ = defaultCreateProc;
	SRefCon createRefCon_ = SRefCon();

	OSAID add(std::shared_ptr<Entry> e);
	std::shared_ptr<Entry> find(OSAID id) const;
	std::shared_ptr<Entry> compileEntry(const std::string& source);
	OSAError compileText(const std::string& source, SInt32 modeFlags, OSAID* idInOut);
	OSAError textDesc(const std::string& utf8, DescType desiredType, AEDesc* result);
	OSAID addValue(const Value& v);
	void scriptFailed(const ScriptError& e, const Entry* entry);
	OSAError eventParameters(const AppleEvent* event, std::optional<Value>* direct,
		std::vector<std::pair<std::string, Value>>* labels);
	OSAError nameOf(const AEDesc* desc, std::string* name, FourCharCode* code);
	OSAError notDefined(const std::string& name);
	OSAError loadEntry(const std::string& bytes, std::shared_ptr<Entry>* out);
	void release(const std::vector<std::shared_ptr<Entry>>& gone);
};

} // namespace osa
} // namespace as

#endif
