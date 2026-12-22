// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Parser: AppleScript source text to a syntax tree.

#ifndef AS_PARSER_H
#define AS_PARSER_H

#include "ast.h"
#include "lexer.h"

#include <string>

namespace as {

// Parses a complete script.  Throws SyntaxError.
ScriptDefP parseScript(const std::string& source);

// The name under which a script keeps its handler of the event with the class and
// ID codes ("sampfoob"), written «event sampfoob» in source.
std::string eventHandlerKey(const std::string& codes);

// Words the language reserves; record labels and identifiers spelled like them need
// vertical bars in source form.
bool isReservedWord(const std::string& word);

// Property terms known to the language core (name -> code and back).
FourCC propertyCode(const std::string& lowerName);
const char* propertyName(FourCC code);

} // namespace as

#endif
