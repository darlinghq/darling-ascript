// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Compiled script files (.scpt, "FasdUAS" data).  The layout is described in
// docs/SCPT.md; it was inferred by compiling scripts of our own with osacompile and
// comparing the output files.

#ifndef AS_SCPT_H
#define AS_SCPT_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace as {

struct ScptError {
	std::string message;
};

// One record of the object stream.
struct ScptObject {
	uint8_t tag = 0;
	int16_t id = 0;
	uint16_t value = 0;            // tags 01, 03: the value
	uint8_t kind = 0;              // tags 0d, 0e: node or vector kind; 0a, 0b, 0f: data kind
	uint16_t flags = 0;            // tag 0d: surface form
	uint16_t from = 0, to = 0;     // tag 0d: token positions in the source
	std::vector<int16_t> refs;     // references to other objects
	std::string data;              // tags 07, 08, 0a, 0b, 0c, 0f, 11: payload
};

class ScptFile {
public:
	// Throws ScptError when the data is not a compiled script this reader knows.
	explicit ScptFile(const std::string& bytes);

	const std::string& version() const { return version_; }
	const ScptObject& object(int16_t id) const;
	bool has(int16_t id) const { return objects_.count(id) != 0; }
	const std::map<int16_t, ScptObject>& objects() const { return objects_; }

private:
	std::string version_;
	std::map<int16_t, ScptObject> objects_;
};

bool isCompiledScript(const std::string& bytes);

// The script's source text as written back from the source tree stored in the file.
// Throws ScptError.
std::string decompileScript(const std::string& bytes);

struct SavedState;
// The values of the script's persistent variables as osascript saves them after a
// run (properties, the state of script objects the script declares, and global
// variables).  Values whose stored form this reader does not know are left out.
// Throws ScptError.
void readScriptState(const std::string& bytes, SavedState* out);

} // namespace as

#endif
