// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Component Manager entry point of AppleScript.component in Darling.
//
// The Component Manager calls the entry point with a ComponentParameters block and
// the instance's storage. The open request creates an AppleScriptComponent and makes
// it the storage, the close request deletes it, and every OSA request is handed to a
// routine below through CallComponentFunctionWithStorage, which passes the storage
// and the request's arguments in the order of the documented OSA call.
//
// Request codes are those of Apple's Open Scripting Architecture Reference and
// Inside Macintosh: Interapplication Communication, chapter 10. The codes of the
// property and handler calls are not documented; OpenScripting and this component
// use the values of OpenScripting's OSAPrivateSelectors.h.

#include <CoreServices/CoreServices.h>

#include <exception>
#include <new>
#include <string>

#include "../src/osa/component.h"
#include "darling_host.h"
#include <OSAPrivateSelectors.h>

// The component's own declarations of the OSA types; the constants come from
// CoreServices, which this file includes, like every other Darling component.
using as::DarlingHost;
using as::osa::AppleScriptComponent;
using as::osa::OSAActiveProcPtr;
using as::osa::OSACreateAppleEventProcPtr;
using as::osa::OSAError;
using as::osa::OSAID;
using as::osa::OSASendProcPtr;
using as::osa::kOSAErrorMessage;
using as::osa::kOSANullScript;

namespace {

// The request codes (OSA.h, AppleScript.h)
enum : SInt16 {
	selLoad = 0x0001,
	selStore = 0x0002,
	selExecute = 0x0003,
	selDisplay = 0x0004,
	selScriptError = 0x0005,
	selDispose = 0x0006,
	selSetScriptInfo = 0x0007,
	selGetScriptInfo = 0x0008,
	selSetActiveProc = 0x0009,
	selGetActiveProc = 0x000A,
	selScriptingComponentName = 0x0102,
	selCompile = 0x0103,
	selCopyID = 0x0104,
	selGetSource = 0x0201,
	selCoerceFromDesc = 0x0301,
	selCoerceToDesc = 0x0302,
	selSetSendProc = 0x0401,
	selGetSendProc = 0x0402,
	selSetCreateProc = 0x0403,
	selGetCreateProc = 0x0404,
	selLoadExecute = 0x0601,
	selCompileExecute = 0x0602,
	selDoScript = 0x0603,
	selExecuteEvent = 0x0803,
	selDoEvent = 0x0804,
	selMakeContext = 0x0805,
	selASInit = 0x1001,
};

// The version that kComponentVersionSelect reports: interface revision 1, implementation 0
constexpr ComponentResult kVersion = 0x00010000;

AppleScriptComponent* self(Handle storage)
{
	return reinterpret_cast<AppleScriptComponent*>(storage);
}

ComponentInstance instanceOf(const ComponentParameters* params)
{
	// Darling's Component Manager puts the instance first on 64-bit machines and
	// last on 32-bit ones (CarbonCore's ComponentManager::getComponentInstance).
#if __LP64__
	return (ComponentInstance) params->params[0];
#else
	return (ComponentInstance) params->params[(params->paramSize / sizeof(long)) - 1];
#endif
}

// ---- the OSA requests ----

ComponentResult doLoad(Handle s, const AEDesc* data, SInt32 mode, OSAID* result)
{
	return self(s)->load(data, mode, result);
}

ComponentResult doStore(Handle s, OSAID id, DescType type, SInt32 mode, AEDesc* result)
{
	return self(s)->store(id, type, mode, result);
}

ComponentResult doExecute(Handle s, OSAID id, OSAID context, SInt32 mode, OSAID* result)
{
	return self(s)->execute(id, context, mode, result);
}

ComponentResult doDisplay(Handle s, OSAID id, DescType type, SInt32 mode, AEDesc* result)
{
	return self(s)->display(id, type, mode, result);
}

ComponentResult doScriptError(Handle s, OSType selector, DescType type, AEDesc* result)
{
	return self(s)->scriptError(selector, type, result);
}

ComponentResult doDispose(Handle s, OSAID id)
{
	return self(s)->dispose(id);
}

ComponentResult doSetActiveProc(Handle s, OSAActiveProcPtr proc, SRefCon refCon)
{
	return self(s)->setActiveProc(proc, refCon);
}

ComponentResult doGetActiveProc(Handle s, OSAActiveProcPtr* proc, SRefCon* refCon)
{
	return self(s)->getActiveProc(proc, refCon);
}

ComponentResult doScriptingComponentName(Handle s, AEDesc* result)
{
	static const char name[] = "AppleScript";
	if (!result)
		return paramErr;
	return AECreateDesc(typeChar, name, sizeof(name) - 1, result);
}

ComponentResult doCompile(Handle s, const AEDesc* source, SInt32 mode, OSAID* id)
{
	return self(s)->compile(source, mode, id);
}

ComponentResult doGetSource(Handle s, OSAID id, DescType type, AEDesc* result)
{
	return self(s)->getSource(id, type, result);
}

ComponentResult doCoerceFromDesc(Handle s, const AEDesc* data, SInt32 mode, OSAID* result)
{
	return self(s)->coerceFromDesc(data, mode, result);
}

ComponentResult doCoerceToDesc(Handle s, OSAID id, DescType type, SInt32 mode, AEDesc* result)
{
	return self(s)->coerceToDesc(id, type, mode, result);
}

ComponentResult doSetSendProc(Handle s, OSASendProcPtr proc, SRefCon refCon)
{
	return self(s)->setSendProc(proc, refCon);
}

ComponentResult doGetSendProc(Handle s, OSASendProcPtr* proc, SRefCon* refCon)
{
	return self(s)->getSendProc(proc, refCon);
}

ComponentResult doSetCreateProc(Handle s, OSACreateAppleEventProcPtr proc, SRefCon refCon)
{
	return self(s)->setCreateProc(proc, refCon);
}

ComponentResult doGetCreateProc(Handle s, OSACreateAppleEventProcPtr* proc, SRefCon* refCon)
{
	return self(s)->getCreateProc(proc, refCon);
}

// OSALoadExecute: OSALoad, OSAExecute, then OSADispose of the loaded script
ComponentResult doLoadExecute(Handle s, const AEDesc* data, OSAID context, SInt32 mode, OSAID* result)
{
	OSAID script = kOSANullScript;
	OSAError err = self(s)->load(data, mode, &script);
	if (err != noErr)
		return err;
	err = self(s)->execute(script, context, mode, result);
	self(s)->dispose(script);
	return err;
}

ComponentResult doCompileExecute(Handle s, const AEDesc* source, OSAID context, SInt32 mode, OSAID* result)
{
	return self(s)->compileExecute(source, context, mode, result);
}

// OSADoScript: compiles and runs the source and gives the result as text of the
// desired type; after a script error, the text is the error message (the reference
// says the result is then the error message, and OSAScriptError has the details).
ComponentResult doDoScript(Handle s, const AEDesc* source, OSAID context, DescType type, SInt32 mode, AEDesc* result)
{
	if (!result)
		return paramErr;
	AEInitializeDesc(result);
	OSAID value = kOSANullScript;
	OSAError err = self(s)->compileExecute(source, context, mode, &value);
	if (err == errOSAScriptError) {
		self(s)->scriptError(kOSAErrorMessage, type, result);
		return err;
	}
	if (err != noErr)
		return err;
	if (value == kOSANullScript)
		return AECreateDesc(type, nullptr, 0, result);
	err = self(s)->display(value, type, mode, result);
	self(s)->dispose(value);
	return err;
}

ComponentResult doMakeContext(Handle s, const AEDesc* name, OSAID parent, OSAID* result)
{
	return self(s)->makeContext(name, parent, result);
}

ComponentResult doCopyID(Handle s, OSAID from, OSAID* to)
{
	return self(s)->copyID(from, to);
}

ComponentResult doGetScriptInfo(Handle s, OSAID id, OSType selector, long* result)
{
	return self(s)->getScriptInfo(id, selector, result);
}

ComponentResult doSetScriptInfo(Handle s, OSAID id, OSType selector, long value)
{
	return self(s)->setScriptInfo(id, selector, value);
}

ComponentResult doExecuteEvent(Handle s, const AppleEvent* event, OSAID context, SInt32 mode, OSAID* result)
{
	return self(s)->executeEvent(event, context, mode, result);
}

ComponentResult doDoEvent(Handle s, const AppleEvent* event, OSAID context, SInt32 mode, AppleEvent* reply)
{
	return self(s)->doEvent(event, context, mode, reply);
}

// ASInit: the stack and heap sizes are limits of the original implementation's
// memory model; this interpreter has none to set.
ComponentResult doASInit(Handle s, SInt32 mode, UInt32 minStack, UInt32 prefStack, UInt32 maxStack,
	UInt32 minHeap, UInt32 prefHeap, UInt32 maxHeap)
{
	return noErr;
}

ComponentResult doGetProperty(Handle s, SInt32 mode, OSAID id, const AEDesc* name, OSAID* result)
{
	return self(s)->getProperty(mode, id, name, result);
}

ComponentResult doSetProperty(Handle s, SInt32 mode, OSAID id, const AEDesc* name, OSAID value)
{
	return self(s)->setProperty(mode, id, name, value);
}

ComponentResult doGetPropertyNames(Handle s, SInt32 mode, OSAID id, AEDescList* result)
{
	return self(s)->getPropertyNames(mode, id, result);
}

ComponentResult doGetHandler(Handle s, SInt32 mode, OSAID id, const AEDesc* name, OSAID* result)
{
	return self(s)->getHandler(mode, id, name, result);
}

ComponentResult doSetHandler(Handle s, SInt32 mode, OSAID id, const AEDesc* name, OSAID handler)
{
	return self(s)->setHandler(mode, id, name, handler);
}

ComponentResult doGetHandlerNames(Handle s, SInt32 mode, OSAID id, AEDescList* result)
{
	return self(s)->getHandlerNames(mode, id, result);
}

struct Request {
	SInt16 what;
	ProcPtr routine;
};

const Request kRequests[] = {
	{selLoad, (ProcPtr) doLoad},
	{selStore, (ProcPtr) doStore},
	{selExecute, (ProcPtr) doExecute},
	{selDisplay, (ProcPtr) doDisplay},
	{selScriptError, (ProcPtr) doScriptError},
	{selDispose, (ProcPtr) doDispose},
	{selSetActiveProc, (ProcPtr) doSetActiveProc},
	{selGetActiveProc, (ProcPtr) doGetActiveProc},
	{selScriptingComponentName, (ProcPtr) doScriptingComponentName},
	{selCompile, (ProcPtr) doCompile},
	{selGetSource, (ProcPtr) doGetSource},
	{selCoerceFromDesc, (ProcPtr) doCoerceFromDesc},
	{selCoerceToDesc, (ProcPtr) doCoerceToDesc},
	{selSetSendProc, (ProcPtr) doSetSendProc},
	{selGetSendProc, (ProcPtr) doGetSendProc},
	{selSetCreateProc, (ProcPtr) doSetCreateProc},
	{selGetCreateProc, (ProcPtr) doGetCreateProc},
	{selLoadExecute, (ProcPtr) doLoadExecute},
	{selCompileExecute, (ProcPtr) doCompileExecute},
	{selDoScript, (ProcPtr) doDoScript},
	{selMakeContext, (ProcPtr) doMakeContext},
	{selCopyID, (ProcPtr) doCopyID},
	{selGetScriptInfo, (ProcPtr) doGetScriptInfo},
	{selSetScriptInfo, (ProcPtr) doSetScriptInfo},
	{selExecuteEvent, (ProcPtr) doExecuteEvent},
	{selDoEvent, (ProcPtr) doDoEvent},
	{selASInit, (ProcPtr) doASInit},
	{kDarlingOSASelectGetProperty, (ProcPtr) doGetProperty},
	{kDarlingOSASelectSetProperty, (ProcPtr) doSetProperty},
	{kDarlingOSASelectGetPropertyNames, (ProcPtr) doGetPropertyNames},
	{kDarlingOSASelectGetHandler, (ProcPtr) doGetHandler},
	{kDarlingOSASelectSetHandler, (ProcPtr) doSetHandler},
	{kDarlingOSASelectGetHandlerNames, (ProcPtr) doGetHandlerNames},
};

ProcPtr routineFor(SInt16 what)
{
	for (const Request& r : kRequests) {
		if (r.what == what)
			return r.routine;
	}
	return nullptr;
}

DarlingHost& host()
{
	static DarlingHost h;
	return h;
}

ComponentResult canDo(Handle, SInt16 what)
{
	switch (what) {
	case kComponentOpenSelect:
	case kComponentCloseSelect:
	case kComponentCanDoSelect:
	case kComponentVersionSelect:
		return 1;
	default:
		return routineFor(what) ? 1 : 0;
	}
}

ComponentResult dispatch(ComponentParameters* params, Handle storage)
{
	switch (params->what) {
	case kComponentOpenSelect: {
		AppleScriptComponent* c = new AppleScriptComponent(&host(), host().localeSettings());
		SetComponentInstanceStorage(instanceOf(params), reinterpret_cast<Handle>(c));
		return noErr;
	}
	case kComponentCloseSelect:
		delete self(storage);
		return noErr;
	case kComponentCanDoSelect:
		return CallComponentFunctionWithStorage(storage, params, (ProcPtr) canDo);
	case kComponentVersionSelect:
		return kVersion;
	}

	ProcPtr routine = routineFor(params->what);
	if (!routine)
		return badComponentSelector;
	if (!storage)
		return badComponentInstance;
	return CallComponentFunctionWithStorage(storage, params, routine);
}

} // namespace

extern "C" __attribute__((visibility("default")))
ComponentResult AppleScriptComponentDispatch(ComponentParameters* params, Handle storage)
{
	// No C++ exception may leave the component: the caller is C code.
	try {
		return dispatch(params, storage);
	} catch (const std::bad_alloc&) {
		return memFullErr;
	} catch (...) {
		return errOSASystemError;
	}
}
