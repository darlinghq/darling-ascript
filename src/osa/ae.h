// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Apple Event Manager functions the OSA component uses.  Inside Darling they
// come from CoreServices (AE.framework).  Elsewhere this header declares the same
// subset with the documented signatures, so the component builds and its tests run
// on Linux against a stand-in implementation (tests/ae_memory.cpp).

#ifndef AS_OSA_AE_H
#define AS_OSA_AE_H

#ifdef AS_DARLING

#include <CoreServices/CoreServices.h>

#else

#include <cstdint>

extern "C" {

typedef int16_t OSErr;
typedef int32_t OSStatus;
typedef int16_t SInt16;
typedef int32_t SInt32;
typedef uint32_t UInt32;
typedef int64_t SInt64;
typedef long Size;
typedef unsigned char Boolean;
typedef uint32_t FourCharCode;
typedef FourCharCode OSType;
typedef FourCharCode DescType;
typedef FourCharCode AEKeyword;

struct AEDesc {
	DescType descriptorType;
	void* dataHandle;
};
typedef AEDesc AEDescList;
typedef AEDescList AERecord;
typedef AEDesc AEAddressDesc;
typedef AERecord AppleEvent;
typedef FourCharCode AEEventClass;
typedef FourCharCode AEEventID;
typedef SInt16 AEReturnID;
typedef SInt32 AETransactionID;
typedef SInt32 AESendMode;
typedef SInt16 AESendPriority;
typedef void* SRefCon;
// The idle and filter procedures take Event Manager types; the component only
// passes them through.
typedef struct OpaqueAEIdleProcPtr* AEIdleUPP;
typedef struct OpaqueAEFilterProcPtr* AEFilterUPP;

void AEInitializeDesc(AEDesc* desc);
OSErr AECreateDesc(DescType typeCode, const void* dataPtr, Size dataSize, AEDesc* result);
OSErr AEDisposeDesc(AEDesc* theAEDesc);
OSErr AEDuplicateDesc(const AEDesc* theAEDesc, AEDesc* result);
Size AEGetDescDataSize(const AEDesc* theAEDesc);
OSErr AEGetDescData(const AEDesc* theAEDesc, void* dataPtr, Size maximumSize);
OSErr AECoerceDesc(const AEDesc* theAEDesc, DescType toType, AEDesc* result);
OSErr AECreateList(const void* factoringPtr, Size factoredSize, Boolean isRecord, AEDescList* resultList);
OSErr AECountItems(const AEDescList* theAEDescList, long* theCount);
OSErr AEPutDesc(AEDescList* theAEDescList, long index, const AEDesc* theAEDesc);
OSErr AEGetNthDesc(const AEDescList* theAEDescList, long index, DescType desiredType, AEKeyword* theAEKeyword, AEDesc* result);
OSErr AEPutParamDesc(AERecord* theAERecord, AEKeyword theAEKeyword, const AEDesc* theAEDesc);
OSErr AEGetParamDesc(const AERecord* theAERecord, AEKeyword theAEKeyword, DescType desiredType, AEDesc* result);
OSErr AECreateAppleEvent(AEEventClass theAEEventClass, AEEventID theAEEventID, const AEAddressDesc* target,
	AEReturnID returnID, AETransactionID transactionID, AppleEvent* result);
OSErr AEGetAttributeDesc(const AppleEvent* theAppleEvent, AEKeyword theAEKeyword, DescType desiredType, AEDesc* result);
OSErr AESend(const AppleEvent* theAppleEvent, AppleEvent* reply, AESendMode sendMode, AESendPriority sendPriority,
	SInt32 timeOutInTicks, AEIdleUPP idleProc, AEFilterUPP filterProc);

} // extern "C"

#endif

#endif
