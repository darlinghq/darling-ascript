// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Unicode text helpers for the AppleScript core.  Text values are stored as UTF-8.
// AppleScript's "character" is a user-perceived character (a grapheme cluster), so
// element access goes through the segmentation functions here.

#ifndef AS_TEXT_H
#define AS_TEXT_H

#include <cstdint>
#include <string>
#include <vector>

namespace as {

std::u32string utf8Decode(const std::string& s);
std::string utf8Encode(const std::u32string& s);
std::string utf8Encode(char32_t c);

// Number of UTF-16 code units, which is how the original counts source offsets.
size_t utf16Length(const std::string& s, size_t byteEnd = std::string::npos);

// Byte ranges [begin, end) of grapheme clusters, words, paragraphs.
struct Span {
	size_t begin, end;
};
std::vector<Span> characterSpans(const std::string& s);
std::vector<Span> wordSpans(const std::string& s);
std::vector<Span> paragraphSpans(const std::string& s);

// Comparison attributes (considering / ignoring).
enum CompareFlags : unsigned {
	kConsiderCase = 1u << 0,
	kConsiderDiacriticals = 1u << 1,
	kConsiderWhiteSpace = 1u << 2,
	kConsiderHyphens = 1u << 3,
	kConsiderPunctuation = 1u << 4,
	kConsiderNumericStrings = 1u << 5,
	kDefaultCompareFlags = kConsiderDiacriticals | kConsiderWhiteSpace | kConsiderHyphens | kConsiderPunctuation,
};

// Returns <0, 0, >0.
int compareText(const std::string& a, const std::string& b, unsigned flags);
bool textEquals(const std::string& a, const std::string& b, unsigned flags);

// Searching honours the same flags.  Returns the byte offset of the match or npos;
// matchEnd receives the byte offset after the match.
size_t findText(const std::string& hay, const std::string& needle, unsigned flags, size_t from,
	size_t* matchEnd);
bool textStartsWith(const std::string& hay, const std::string& needle, unsigned flags);
bool textEndsWith(const std::string& hay, const std::string& needle, unsigned flags);

char32_t simpleLower(char32_t c);

} // namespace as

#endif
