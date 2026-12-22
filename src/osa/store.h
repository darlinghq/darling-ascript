// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The stored form of a script that OSAStore writes and OSALoad reads: the script's
// source text and its persistent variables.  The layout is ours and is described in
// docs/STORE.md.

#ifndef AS_OSA_STORE_H
#define AS_OSA_STORE_H

#include "../core/runtime.h"

#include <cstdint>
#include <string>
#include <vector>

namespace as {
namespace osa {

struct StoredScript {
	enum : uint16_t {
		PreventGetSource = 1,  // stored with kOSAModePreventGetSource
		// not a script context: a compiled script whose run handler OSAExecute
		// does not call, and which takes no events
		NotContext = 2
	};
	uint16_t flags = 0;
	// The script's source, then the sources compiled into it with
	// kOSAModeAugmentContext, in that order.
	std::vector<std::string> sources;
	SavedState state;
};

std::string encodeStoredScript(const StoredScript& s);
// False when the data is not in this format (or is damaged).
bool decodeStoredScript(const std::string& bytes, StoredScript* out);
bool isStoredScript(const std::string& bytes);

} // namespace osa
} // namespace as

#endif
