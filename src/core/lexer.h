// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tokeniser for AppleScript source text.

#ifndef AS_LEXER_H
#define AS_LEXER_H

#include <string>
#include <vector>

namespace as {

enum class Tok {
	Word,       // identifier or keyword (keywords are recognised by the parser)
	Piped,      // |identifier|, never a keyword
	Integer,
	Real,
	String,
	Chevron,    // «class xxxx» etc.; text holds the inside
	Op,         // punctuation and operators; text holds the canonical spelling
	Possessive, // 's
	Newline,
	End,
};

struct Token {
	Tok kind;
	std::string text;   // canonical text (identifier case-normalised to first spelling)
	std::string lower;  // lower-cased text for keyword matching (Word only)
	size_t begin, end;  // byte offsets in the source
	double real = 0;
	long long integer = 0;
	// Newline tokens produced by comments: text is "--" or "(*".  blockOpen is set while a
	// block comment has not yet been followed by a line break; the original rejects other
	// tokens after a block comment on the same line.
	bool blockOpen = false;
};

struct SyntaxError {
	std::string message;
	size_t begin, end;
	int number = 0;      // 0: derived from the message (-2740 or -2741)
	bool noRange = false;
};

// Throws SyntaxError.
std::vector<Token> tokenize(const std::string& src);

} // namespace as

#endif
