// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Constants of the Open Scripting Architecture and the Apple Event Manager that the
// AppleScript component uses, with the values given in Apple's public OSA and
// Apple Event Manager references.  They are kept in a namespace of their own so
// that they cannot collide with the system headers inside Darling.

#ifndef AS_OSA_OSA_H
#define AS_OSA_OSA_H

#include "ae.h"

namespace as {
namespace osa {

constexpr FourCharCode code(const char (&s)[5])
{
	return (FourCharCode(uint8_t(s[0])) << 24) | (FourCharCode(uint8_t(s[1])) << 16) | (FourCharCode(uint8_t(s[2])) << 8) | uint8_t(s[3]);
}

typedef UInt32 OSAID;
typedef OSStatus OSAError;

constexpr OSAID kOSANullScript = 0;

// mode flags
constexpr SInt32 kOSAModeNull = 0;
constexpr SInt32 kOSAModePreventGetSource = 0x00000001;
constexpr SInt32 kOSAModeCompileIntoContext = 0x00000002;
constexpr SInt32 kOSAModeAugmentContext = 0x00000004;
constexpr SInt32 kOSAModeDisplayForHumans = 0x00000008;
constexpr SInt32 kOSAModeNeverInteract = 0x00000010;
constexpr SInt32 kOSAModeCanInteract = 0x00000020;
constexpr SInt32 kOSAModeAlwaysInteract = 0x00000030;
constexpr SInt32 kOSAModeDontReconnect = 0x00000080;
constexpr SInt32 kOSAModeDontStoreParent = 0x00010000;
constexpr SInt32 kOSAModeDontDefine = 0x00000001; // OSASetProperty, OSASetHandler

// hook procedures
typedef OSErr (*OSAActiveProcPtr)(SRefCon refCon);
typedef OSErr (*OSASendProcPtr)(const AppleEvent* theAppleEvent, AppleEvent* reply, AESendMode sendMode,
	AESendPriority sendPriority, SInt32 timeOutInTicks, AEIdleUPP idleProc, AEFilterUPP filterProc, SRefCon refCon);
typedef OSErr (*OSACreateAppleEventProcPtr)(AEEventClass theAEEventClass, AEEventID theAEEventID,
	const AEAddressDesc* target, SInt16 returnID, SInt32 transactionID, AppleEvent* result, SRefCon refCon);

// OSAScriptError selectors
constexpr OSType kOSAErrorNumber = code("errn");
constexpr OSType kOSAErrorMessage = code("errs");
constexpr OSType kOSAErrorBriefMessage = code("errb");
constexpr OSType kOSAErrorApp = code("erap");
constexpr OSType kOSAErrorPartialResult = code("ptlr");
constexpr OSType kOSAErrorOffendingObject = code("erob");
constexpr OSType kOSAErrorExpectedType = code("errt");
constexpr OSType kOSAErrorRange = code("erng");
constexpr DescType typeOSAErrorRange = code("erng");
constexpr AEKeyword keyOSASourceStart = code("srcs");
constexpr AEKeyword keyOSASourceEnd = code("srce");

// Apple events (AEDataModel.h, AERegistry.h, ASRegistry.h)
constexpr DescType kCoreEventClass = code("aevt");
constexpr DescType kAEOpenApplication = code("oapp");
constexpr DescType kAEOpenDocuments = code("odoc");
constexpr DescType kAEQuitApplication = code("quit");
constexpr DescType kAEReopenApplication = code("rapp");
constexpr DescType kAEAnswer = code("ansr");
constexpr DescType kASAppleScriptSuite = code("ascr");
constexpr DescType kASSubroutineEvent = code("psbr");
constexpr AEKeyword keyASSubroutineName = code("snam");
constexpr AEKeyword keyDirectObject = code("----");
constexpr AEKeyword keyErrorNumber = code("errn");
constexpr AEKeyword keyErrorString = code("errs");
constexpr AEKeyword keyEventClassAttr = code("evcl");
constexpr AEKeyword keyEventIDAttr = code("evid");
constexpr SInt16 kAutoGenerateReturnID = -1;
constexpr SInt32 kAnyTransactionID = 0;
constexpr DescType typeProcessSerialNumber = code("psn ");

// OSAGetScriptInfo and OSASetScriptInfo selectors
constexpr OSType kOSAScriptIsModified = code("modi");
constexpr OSType kOSAScriptIsTypeCompiledScript = code("cscr");
constexpr OSType kOSAScriptIsTypeScriptValue = code("valu");
constexpr OSType kOSAScriptIsTypeScriptContext = code("cntx");
constexpr OSType kOSAScriptBestType = code("best");
constexpr OSType kOSACanGetSource = code("gsrc");

// result codes
constexpr OSAError paramErr = -50;
constexpr OSAError errAEEventNotHandled = -1708;
constexpr OSAError noErr = 0;
constexpr OSAError errAECoercionFail = -1700;
constexpr OSAError errAEDescNotFound = -1701;
constexpr OSAError errAECorruptData = -1702;
constexpr OSAError errAEWrongDataType = -1703;
constexpr OSAError errOSASystemError = -1750;
constexpr OSAError errOSAInvalidID = -1751;
constexpr OSAError errOSABadStorageType = -1752;
constexpr OSAError errOSAScriptError = -1753;
constexpr OSAError errOSABadSelector = -1754;
constexpr OSAError errOSASourceNotAvailable = -1756;
constexpr OSAError userCanceledErr = -128;
constexpr OSAError errOSACantCoerce = errAECoercionFail;
constexpr OSAError errOSACorruptData = errAECorruptData;

// descriptor types
constexpr DescType typeWildCard = code("****");
constexpr DescType typeBoolean = code("bool");
constexpr DescType typeTrue = code("true");
constexpr DescType typeFalse = code("fals");
constexpr DescType typeSInt16 = code("shor");
constexpr DescType typeSInt32 = code("long");
constexpr DescType typeUInt32 = code("magn");
constexpr DescType typeSInt64 = code("comp");
constexpr DescType typeIEEE32BitFloatingPoint = code("sing");
constexpr DescType typeIEEE64BitFloatingPoint = code("doub");
constexpr DescType typeChar = code("TEXT");
constexpr DescType typeUTF8Text = code("utf8");
constexpr DescType typeUnicodeText = code("utxt");
constexpr DescType typeAEList = code("list");
constexpr DescType typeAERecord = code("reco");
constexpr DescType typeLongDateTime = code("ldt ");
constexpr DescType typeType = code("type");
constexpr DescType typeEnumerated = code("enum");
constexpr DescType typeNull = code("null");
constexpr DescType typeFileURL = code("furl");
constexpr DescType typeObjectSpecifier = code("obj ");
constexpr DescType typeScript = code("scpt");
constexpr DescType typeOSAGenericStorage = code("scpt");
constexpr DescType cMissingValue = code("msng");
constexpr AEKeyword keyASUserRecordFields = code("usrf");
constexpr DescType typeProperty = code("prop");
constexpr DescType pTextItemDelimiters = code("txdl");
constexpr DescType pName = code("pnam");

} // namespace osa
} // namespace as

#endif
