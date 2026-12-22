// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A small in-memory implementation of the Apple Event Manager functions declared in
// src/osa/ae.h, for the component's unit tests on systems without Darling.  It only
// models what the tests need: plain data descriptors, lists and records.  Inside
// Darling the component uses the real Apple Event Manager instead.

#include "../src/osa/ae.h"

#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace {

const DescType kList = 0x6c697374;   // 'list'
const DescType kRecord = 0x7265636f; // 'reco'
const DescType kAny = 0x2a2a2a2a;    // '****'
const OSErr kCoercionFail = -1700, kNotFound = -1701, kBadIndex = -1719;

struct Storage {
	std::string bytes;
	bool isList = false;
	std::vector<std::pair<AEKeyword, AEDesc>> items;
};

Storage* storage(const AEDesc* d)
{
	return static_cast<Storage*>(d->dataHandle);
}

bool isListType(const AEDesc* d)
{
	Storage* s = storage(d);
	return s && s->isList;
}

} // namespace

extern "C" {

void AEInitializeDesc(AEDesc* desc)
{
	desc->descriptorType = 0x6e756c6c; // 'null'
	desc->dataHandle = nullptr;
}

OSErr AECreateDesc(DescType typeCode, const void* dataPtr, Size dataSize, AEDesc* result)
{
	auto* s = new Storage;
	if (dataPtr && dataSize > 0) s->bytes.assign(static_cast<const char*>(dataPtr), size_t(dataSize));
	result->descriptorType = typeCode;
	result->dataHandle = s;
	return 0;
}

OSErr AEDisposeDesc(AEDesc* d)
{
	if (Storage* s = storage(d)) {
		for (auto& item : s->items) AEDisposeDesc(&item.second);
		delete s;
	}
	AEInitializeDesc(d);
	return 0;
}

OSErr AEDuplicateDesc(const AEDesc* d, AEDesc* result)
{
	Storage* s = storage(d);
	auto* copy = new Storage;
	if (s) {
		copy->bytes = s->bytes;
		copy->isList = s->isList;
		for (auto& item : s->items) {
			AEDesc dup;
			AEDuplicateDesc(&item.second, &dup);
			copy->items.push_back({item.first, dup});
		}
	}
	result->descriptorType = d->descriptorType;
	result->dataHandle = copy;
	return 0;
}

Size AEGetDescDataSize(const AEDesc* d)
{
	Storage* s = storage(d);
	return s && !s->isList ? Size(s->bytes.size()) : 0;
}

OSErr AEGetDescData(const AEDesc* d, void* dataPtr, Size maximumSize)
{
	Storage* s = storage(d);
	if (!s) return 0;
	size_t n = std::min(size_t(maximumSize), s->bytes.size());
	memcpy(dataPtr, s->bytes.data(), n);
	return 0;
}

OSErr AECoerceDesc(const AEDesc* d, DescType toType, AEDesc* result)
{
	if (toType == d->descriptorType || toType == kAny) return AEDuplicateDesc(d, result);
	// records may be relabeled as another record type, nothing else is converted here
	if (isListType(d) && d->descriptorType != kList && toType != kList) {
		OSErr err = AEDuplicateDesc(d, result);
		result->descriptorType = toType;
		return err;
	}
	return kCoercionFail;
}

OSErr AECreateList(const void*, Size, Boolean isRecord, AEDescList* result)
{
	auto* s = new Storage;
	s->isList = true;
	result->descriptorType = isRecord ? kRecord : kList;
	result->dataHandle = s;
	return 0;
}

OSErr AECountItems(const AEDescList* list, long* count)
{
	if (!isListType(list)) return -1704;
	*count = long(storage(list)->items.size());
	return 0;
}

OSErr AEPutDesc(AEDescList* list, long index, const AEDesc* d)
{
	if (!isListType(list)) return -1704;
	Storage* s = storage(list);
	AEDesc dup;
	AEDuplicateDesc(d, &dup);
	if (index <= 0 || size_t(index) > s->items.size()) {
		s->items.push_back({0, dup});
	} else {
		AEDisposeDesc(&s->items[index - 1].second);
		s->items[index - 1].second = dup;
	}
	return 0;
}

OSErr AEGetNthDesc(const AEDescList* list, long index, DescType desiredType, AEKeyword* key, AEDesc* result)
{
	if (!isListType(list)) return -1704;
	Storage* s = storage(list);
	if (index < 1 || size_t(index) > s->items.size()) return kBadIndex;
	if (key) *key = s->items[index - 1].first;
	return AECoerceDesc(&s->items[index - 1].second, desiredType, result);
}

OSErr AEPutParamDesc(AERecord* rec, AEKeyword key, const AEDesc* d)
{
	if (!isListType(rec)) return -1704;
	Storage* s = storage(rec);
	AEDesc dup;
	AEDuplicateDesc(d, &dup);
	for (auto& item : s->items) {
		if (item.first == key) {
			AEDisposeDesc(&item.second);
			item.second = dup;
			return 0;
		}
	}
	s->items.push_back({key, dup});
	return 0;
}

OSErr AEGetParamDesc(const AERecord* rec, AEKeyword key, DescType desiredType, AEDesc* result)
{
	if (!isListType(rec)) return -1704;
	for (auto& item : storage(rec)->items)
		if (item.first == key) return AECoerceDesc(&item.second, desiredType, result);
	return kNotFound;
}

// Apple events are records whose attributes are kept as keyed items too.
OSErr AECreateAppleEvent(AEEventClass eventClass, AEEventID eventID, const AEAddressDesc* target,
	AEReturnID returnID, AETransactionID transactionID, AppleEvent* result)
{
	AECreateList(nullptr, 0, true, result);
	result->descriptorType = 0x61657674; // 'aevt'
	AEDesc d;
	AECreateDesc(0x74797065, &eventClass, sizeof eventClass, &d); // 'type'
	AEPutParamDesc(result, 0x6576636c, &d); // 'evcl'
	AEDisposeDesc(&d);
	AECreateDesc(0x74797065, &eventID, sizeof eventID, &d);
	AEPutParamDesc(result, 0x65766964, &d); // 'evid'
	AEDisposeDesc(&d);
	if (target) AEPutParamDesc(result, 0x61646472, target); // 'addr'
	return 0;
}

OSErr AEGetAttributeDesc(const AppleEvent* event, AEKeyword key, DescType desiredType, AEDesc* result)
{
	return AEGetParamDesc(event, key, desiredType, result);
}

// Sending is not modelled: the tests count the calls.
int aeMemorySendCount = 0;

OSErr AESend(const AppleEvent*, AppleEvent* reply, AESendMode, AESendPriority, SInt32, AEIdleUPP, AEFilterUPP)
{
	aeMemorySendCount++;
	if (reply) AEInitializeDesc(reply);
	return 0;
}

} // extern "C"
