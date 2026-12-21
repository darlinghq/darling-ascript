// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lexer.h"
#include "text.h"

#include <cstdlib>
#include <cstring>
#include <map>

namespace as {

static bool startsWith(const std::string& s, size_t i, const char* p)
{
	return s.compare(i, strlen(p), p) == 0;
}

static bool isIdentStart(const std::string& s, size_t i)
{
	unsigned char c = s[i];
	if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')
		return true;
	if (c < 0x80)
		return false;
	// Non-ASCII: letters are identifier characters, operator symbols are not.
	static const char* const symbols[] = { "¬", "≠", "≤", "≥", "«", "»", "÷", "×", "“", "”", " ", nullptr };
	for (int k = 0; symbols[k]; k++)
		if (startsWith(s, i, symbols[k]))
			return false;
	return true;
}

static bool isIdentChar(const std::string& s, size_t i)
{
	unsigned char c = s[i];
	return isIdentStart(s, i) || (c >= '0' && c <= '9');
}

static size_t charLen(const std::string& s, size_t i)
{
	unsigned char c = s[i];
	if (c < 0x80) return 1;
	if ((c & 0xE0) == 0xC0) return 2;
	if ((c & 0xF0) == 0xE0) return 3;
	if ((c & 0xF8) == 0xF0) return 4;
	return 1;
}

static std::string lowerOf(const std::string& s)
{
	std::u32string u = utf8Decode(s);
	for (auto& c : u)
		c = simpleLower(c);
	return utf8Encode(u);
}

std::vector<Token> tokenize(const std::string& src)
{
	std::vector<Token> out;
	std::map<std::string, std::string> spelling; // lower -> first spelling
	size_t i = 0;
	size_t n = src.size();
	auto push = [&](Tok k, std::string text, size_t b, size_t e) -> Token& {
		Token t;
		t.kind = k;
		t.text = std::move(text);
		t.begin = b;
		t.end = e;
		out.push_back(std::move(t));
		return out.back();
	};
	// skip a UTF-8 byte order mark
	if (startsWith(src, 0, "\xEF\xBB\xBF"))
		i = 3;
	while (i < n) {
		unsigned char c = src[i];
		if (c == ' ' || c == '\t' || c == '\f' || c == '\v') { i++; continue; }
		if (startsWith(src, i, "\xC2\xA0")) { i += 2; continue; }
		if (c == '\r' || c == '\n') {
			size_t b = i;
			i++;
			if (c == '\r' && i < n && src[i] == '\n') i++;
			if (out.empty() || out.back().kind != Tok::Newline)
				push(Tok::Newline, "\n", b, i);
			else
				out.back().blockOpen = false;
			continue;
		}
		if (startsWith(src, i, "¬")) {
			// continuation: swallow everything up to and including the next line break
			i += 2;
			while (i < n && (src[i] == ' ' || src[i] == '\t')) i++;
			if (i < n && src[i] == '\r') { i++; if (i < n && src[i] == '\n') i++; }
			else if (i < n && src[i] == '\n') i++;
			continue;
		}
		if (startsWith(src, i, "--") || c == '#') {
			size_t b = i;
			while (i < n && src[i] != '\r' && src[i] != '\n') i++;
			if (out.empty() || out.back().kind != Tok::Newline)
				push(Tok::Newline, "--", b, i);
			continue;
		}
		if (startsWith(src, i, "(*")) {
			size_t b = i;
			int depth = 0;
			while (i < n) {
				if (startsWith(src, i, "(*")) { depth++; i += 2; continue; }
				if (startsWith(src, i, "*)")) { depth--; i += 2; if (!depth) break; continue; }
				if (src[i] == '"') {
					// strings inside comments are skipped as a whole
					i++;
					while (i < n && src[i] != '"') { if (src[i] == '\\') i++; i++; }
					if (i < n) i++;
					continue;
				}
				i++;
			}
			if (depth)
				throw SyntaxError{"Expected “*)” but found end of script.", n, n};
			if (out.empty() || out.back().kind != Tok::Newline) {
				Token& t = push(Tok::Newline, "(*", b, i);
				t.blockOpen = true;
			}
			continue;
		}
		if (c == '"' || startsWith(src, i, "“")) {
			bool curly = c != '"';
			size_t b = i;
			i += curly ? 3 : 1;
			std::string text;
			for (;;) {
				if (i >= n)
					throw SyntaxError{"Expected “\"” but found end of script.", n, n};
				if (src[i] == '"' || startsWith(src, i, "”")) {
					i += src[i] == '"' ? 1 : 3;
					break;
				}
				if (src[i] == '\\' && i + 1 < n) {
					char e = src[i + 1];
					switch (e) {
						case '"': text += '"'; i += 2; continue;
						case '\\': text += '\\'; i += 2; continue;
						case 'n': text += '\n'; i += 2; continue;
						case 't': text += '\t'; i += 2; continue;
						case 'r': text += '\r'; i += 2; continue;
						default:
							throw SyntaxError{"Expected “\"” but found unknown token.", i, i + 2};
					}
				}
				text += src[i++];
			}
			push(Tok::String, text, b, i);
			continue;
		}
		if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < n && src[i + 1] >= '0' && src[i + 1] <= '9')) {
			size_t b = i;
			bool isReal = false;
			while (i < n && src[i] >= '0' && src[i] <= '9') i++;
			if (i < n && src[i] == '.' && !(i + 1 < n && isIdentStart(src, i + 1))) {
				isReal = true;
				i++;
				while (i < n && src[i] >= '0' && src[i] <= '9') i++;
			}
			if (i < n && (src[i] == 'e' || src[i] == 'E')) {
				size_t j = i + 1;
				if (j < n && (src[j] == '+' || src[j] == '-')) j++;
				if (j < n && src[j] >= '0' && src[j] <= '9') {
					isReal = true;
					i = j;
					while (i < n && src[i] >= '0' && src[i] <= '9') i++;
				}
			}
			if (i < n && isIdentStart(src, i)) {
				size_t e = i;
				while (e < n && isIdentChar(src, e)) e += charLen(src, e);
				throw SyntaxError{"A identifier can’t go after this number.", b, e};
			}
			std::string text = src.substr(b, i - b);
			double v = strtod(text.c_str(), nullptr);
			if (!isReal && text.size() < 18) {
				Token& t = push(Tok::Integer, text, b, i);
				t.integer = strtoll(text.c_str(), nullptr, 10);
				t.real = v;
			} else {
				Token& t = push(Tok::Real, text, b, i);
				t.real = v;
			}
			continue;
		}
		if (c == '|') {
			size_t b = i++;
			std::string text;
			while (i < n && src[i] != '|') {
				if (src[i] == '\r' || src[i] == '\n')
					throw SyntaxError{"Expected “|” but found end of line.", b, i};
				text += src[i++];
			}
			if (i >= n)
				throw SyntaxError{"Expected “|” but found end of script.", n, n};
			i++;
			Token& t = push(Tok::Piped, text, b, i);
			t.lower = lowerOf(text);
			continue;
		}
		if (startsWith(src, i, "«")) {
			size_t b = i;
			i += 2;
			std::string text;
			while (i < n && !startsWith(src, i, "»")) text += src[i++];
			if (i >= n)
				throw SyntaxError{"Expected “»” but found end of script.", n, n};
			i += 2;
			push(Tok::Chevron, text, b, i);
			continue;
		}
		if (c == '\'' || startsWith(src, i, "’")) {
			size_t l = c == '\'' ? 1 : 3;
			if (i + l < n && (src[i + l] == 's' || src[i + l] == 'S') && !(i + l + 1 < n && isIdentChar(src, i + l + 1))) {
				push(Tok::Possessive, "'s", i, i + l + 1);
				i += l + 1;
				continue;
			}
		}
		if (isIdentStart(src, i)) {
			size_t b = i;
			while (i < n && isIdentChar(src, i)) i += charLen(src, i);
			std::string text = src.substr(b, i - b);
			{
				// negated contractions: isn't, doesn't, don't, aren't
				std::string l = lowerOf(text);
				if ((l == "isn" || l == "doesn" || l == "don" || l == "aren") && i < n) {
					size_t q = src[i] == '\'' ? 1 : (startsWith(src, i, "’") ? 3 : 0);
					if (q && i + q < n && (src[i + q] == 't' || src[i + q] == 'T')) {
						i += q + 1;
						text = l + "'t";
					}
				}
			}
			std::string low = lowerOf(text);
			auto it = spelling.find(low);
			if (it == spelling.end())
				spelling[low] = text;
			else
				text = it->second;
			Token& t = push(Tok::Word, text, b, i);
			t.lower = low;
			continue;
		}
		// operators
		static const struct { const char* src; const char* canon; } ops[] = {
			{"≠", "≠"}, {"≤", "≤"}, {"≥", "≥"}, {"÷", "÷"}, {"×", "*"},
			{"<=", "≤"}, {">=", "≥"}, {"/=", "≠"}, {"<>", "≠"},
			{"&", "&"}, {"(", "("}, {")", ")"}, {"{", "{"}, {"}", "}"}, {",", ","}, {":", ":"},
			{"+", "+"}, {"-", "-"}, {"*", "*"}, {"/", "/"}, {"^", "^"}, {"=", "="}, {"<", "<"}, {">", ">"},
			{nullptr, nullptr}};
		bool found = false;
		for (int k = 0; ops[k].src; k++) {
			if (startsWith(src, i, ops[k].src)) {
				size_t l = strlen(ops[k].src);
				push(Tok::Op, ops[k].canon, i, i + l);
				i += l;
				found = true;
				break;
			}
		}
		if (found) continue;
		size_t l = charLen(src, i);
		throw SyntaxError{"Expected expression but found unknown token.", i, i + l};
	}
	push(Tok::End, "", n, n);
	return out;
}

} // namespace as
