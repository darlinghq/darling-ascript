// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Conversion between script values and Apple Event descriptors, built only on the
// Apple Event Manager's public functions.

#ifndef AS_OSA_AEDESC_H
#define AS_OSA_AEDESC_H

#include "osa.h"

#include <string>

namespace as {

struct Value;

namespace osa {

// The descriptor for a value; one descriptor type per value kind (see the README).
// Values that have no descriptor form yet (script objects, handlers, references to
// values inside the script) give errOSACantCoerce.
OSAError valueToDesc(const Value& v, AEDesc* result);

// The value for a descriptor.  Types without a value kind of their own become raw
// data («data ...»).
OSAError descToValue(const AEDesc* desc, Value* result);

// Text descriptors: typeUnicodeText (UTF-16 in host byte order), typeUTF8Text and
// typeChar.  textOf returns false for other types.
OSAError makeTextDesc(const std::string& utf8, DescType type, AEDesc* result);
bool textOf(const AEDesc* desc, std::string* utf8);

} // namespace osa
} // namespace as

#endif
