// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later

#include "text.h"

#include <algorithm>
#include <cstring>

namespace as {

std::u32string utf8Decode(const std::string& s)
{
	std::u32string out;
	out.reserve(s.size());
	size_t i = 0;
	while (i < s.size()) {
		unsigned char c = s[i];
		char32_t cp;
		int n;
		if (c < 0x80) { cp = c; n = 1; }
		else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
		else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
		else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
		else { out.push_back(0xFFFD); i++; continue; }
		if (i + n > s.size()) { out.push_back(0xFFFD); break; }
		for (int k = 1; k < n; k++)
			cp = (cp << 6) | (s[i + k] & 0x3F);
		out.push_back(cp);
		i += n;
	}
	return out;
}

std::string utf8Encode(char32_t c)
{
	std::string out;
	if (c < 0x80) out += char(c);
	else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 0x3F)); }
	else if (c < 0x10000) {
		out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F));
	} else {
		out += char(0xF0 | (c >> 18)); out += char(0x80 | ((c >> 12) & 0x3F));
		out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F));
	}
	return out;
}

std::string utf8Encode(const std::u32string& s)
{
	std::string out;
	for (char32_t c : s)
		out += utf8Encode(c);
	return out;
}

static size_t seqLen(unsigned char c)
{
	if (c < 0x80) return 1;
	if ((c & 0xE0) == 0xC0) return 2;
	if ((c & 0xF0) == 0xE0) return 3;
	if ((c & 0xF8) == 0xF0) return 4;
	return 1;
}

static char32_t decodeAt(const std::string& s, size_t i, size_t* len)
{
	size_t n = seqLen(s[i]);
	if (i + n > s.size()) n = 1;
	*len = n;
	unsigned char c = s[i];
	if (n == 1) return c;
	char32_t cp = c & (0xFF >> (n + 1));
	for (size_t k = 1; k < n; k++)
		cp = (cp << 6) | (s[i + k] & 0x3F);
	return cp;
}

size_t utf16Length(const std::string& s, size_t byteEnd)
{
	if (byteEnd > s.size()) byteEnd = s.size();
	size_t n = 0;
	for (size_t i = 0; i < byteEnd;) {
		size_t len;
		char32_t c = decodeAt(s, i, &len);
		n += c >= 0x10000 ? 2 : 1;
		i += len;
	}
	return n;
}

// ---- character classes ----

static bool isCombining(char32_t c)
{
	return (c >= 0x300 && c <= 0x36F) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF)
		|| (c >= 0x20D0 && c <= 0x20FF) || (c >= 0xFE20 && c <= 0xFE2F) || (c >= 0xFE00 && c <= 0xFE0F)
		|| (c >= 0xE0100 && c <= 0xE01EF) || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F)
		|| (c >= 0x0483 && c <= 0x0489) || (c >= 0x0591 && c <= 0x05BD) || (c >= 0x064B && c <= 0x065F)
		|| (c >= 0x0900 && c <= 0x0903) || (c >= 0x093A && c <= 0x094F) || c == 0x200C;
}

static bool isRegionalIndicator(char32_t c)
{
	return c >= 0x1F1E6 && c <= 0x1F1FF;
}

static bool isSpaceChar(char32_t c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x0B || c == 0x0C || c == 0xA0
		|| c == 0x2028 || c == 0x2029 || (c >= 0x2000 && c <= 0x200A) || c == 0x3000 || c == 0x202F
		|| c == 0x205F || c == 0x1680 || c == 0x85;
}

static bool isHyphenChar(char32_t c)
{
	return c == '-' || c == 0x2010 || c == 0x2011 || c == 0x2012 || c == 0x2013 || c == 0x2014 || c == 0x2212
		|| c == 0xAD;
}

static bool isPunctChar(char32_t c)
{
	if (c < 0x80)
		return strchr("!\"#%&'()*,./:;?@[\\]_{}", int(c)) != nullptr && c != 0;
	return c == 0xA1 || c == 0xA7 || c == 0xAB || c == 0xB6 || c == 0xB7 || c == 0xBB || c == 0xBF
		|| (c >= 0x2016 && c <= 0x2027) || (c >= 0x2030 && c <= 0x205E) || (c >= 0x3001 && c <= 0x3003);
}

static bool isDigitChar(char32_t c)
{
	return c >= '0' && c <= '9';
}

static bool isLetterChar(char32_t c)
{
	if (c < 0x80)
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
	if (isSpaceChar(c) || isPunctChar(c) || isHyphenChar(c) || isCombining(c))
		return false;
	if (c >= 0x80 && c <= 0xBF) return c == 0xAA || c == 0xB5 || c == 0xBA;
	if (c == 0xD7 || c == 0xF7) return false;
	if (c >= 0x2000 && c <= 0x2BFF) return false; // general punctuation, symbols, arrows
	if (c >= 0x1F000 && c <= 0x1FAFF) return false; // emoji and pictographs
	if (c >= 0xE000 && c <= 0xF8FF) return false;
	return true;
}

char32_t simpleLower(char32_t c)
{
	if (c < 0x80) return (c >= 'A' && c <= 'Z') ? c + 32 : c;
	if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
	if (c >= 0x100 && c <= 0x137) return c | 1;
	if (c >= 0x139 && c <= 0x148) return (c & 1) ? c + 1 : c;
	if (c >= 0x14A && c <= 0x177) return c | 1;
	if (c == 0x178) return 0xFF;
	if (c >= 0x179 && c <= 0x17E) return (c & 1) ? c + 1 : c;
	if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) return c + 32;
	if (c >= 0x410 && c <= 0x42F) return c + 32;
	if (c >= 0x400 && c <= 0x40F) return c + 0x50;
	return c;
}

static bool isUpper(char32_t c)
{
	return simpleLower(c) != c;
}

static const char latin1Base[] = "AAAAAA.CEEEEIIII.NOOOOO..UUUUY..aaaaaa.ceeeeiiii.nooooo..uuuuy.y";
static const char latinABase[] =
	"AaAaAa" "CcCcCcCc" "DdDd" "EeEeEeEeEe" "GgGgGgGg" "HhHh" "IiIiIiIiIi" ".." "Jj" "Kk." "LlLlLlLlLl"
	"NnNnNn..." "OoOoOo" ".." "RrRrRr" "SsSsSsSs" "TtTtTt" "UuUuUuUuUuUu" "Ww" "YyY" "ZzZzZz" ".";

static char32_t stripDiacritic(char32_t c)
{
	if (c >= 0xC0 && c <= 0xFF) {
		char b = latin1Base[c - 0xC0];
		return b == '.' ? c : char32_t(b);
	}
	if (c >= 0x100 && c <= 0x17F) {
		char b = latinABase[c - 0x100];
		return b == '.' ? c : char32_t(b);
	}
	return c;
}

// ---- segmentation ----

std::vector<Span> characterSpans(const std::string& s)
{
	std::vector<Span> out;
	size_t i = 0;
	while (i < s.size()) {
		size_t len;
		char32_t c = decodeAt(s, i, &len);
		size_t start = i;
		i += len;
		if (c == '\r' && i < s.size() && s[i] == '\n') {
			i++;
		} else {
			bool ri = isRegionalIndicator(c);
			while (i < s.size()) {
				char32_t n = decodeAt(s, i, &len);
				if (isCombining(n)) { i += len; continue; }
				if (n == 0x200D) { // zero width joiner: glue the next character
					i += len;
					if (i < s.size()) { decodeAt(s, i, &len); i += len; }
					continue;
				}
				if (ri && isRegionalIndicator(n)) { i += len; ri = false; continue; }
				break;
			}
		}
		out.push_back({start, i});
	}
	return out;
}

enum WordClass { WC_Other, WC_Letter, WC_Digit, WC_ExtNumLet, WC_MidLetter, WC_MidNumLet, WC_MidNum, WC_Extend };

static WordClass wordClass(char32_t c)
{
	if (isDigitChar(c)) return WC_Digit;
	if (c == '_') return WC_ExtNumLet;
	if (c == '.' || c == '\'' || c == 0x2019 || c == 0x2018) return WC_MidNumLet;
	if (c == 0xB7 || c == 0x2027) return WC_MidLetter;
	if (c == ',' || c == ';') return WC_MidNum;
	if (isCombining(c) || c == 0x200D) return WC_Extend;
	if (isLetterChar(c)) return WC_Letter;
	return WC_Other;
}

std::vector<Span> wordSpans(const std::string& s)
{
	struct C { char32_t c; size_t b, e; WordClass w; };
	std::vector<C> cs;
	for (size_t i = 0; i < s.size();) {
		size_t len;
		char32_t c = decodeAt(s, i, &len);
		cs.push_back({c, i, i + len, wordClass(c)});
		i += len;
	}
	std::vector<Span> out;
	size_t k = 0;
	while (k < cs.size()) {
		WordClass w = cs[k].w;
		if (w != WC_Letter && w != WC_Digit && w != WC_ExtNumLet) { k++; continue; }
		size_t start = k;
		WordClass last = w;
		k++;
		while (k < cs.size()) {
			WordClass n = cs[k].w;
			if (n == WC_Extend) { k++; continue; }
			if (n == WC_Letter || n == WC_Digit || n == WC_ExtNumLet) { last = n; k++; continue; }
			if (k + 1 < cs.size()) {
				WordClass nn = cs[k + 1].w;
				bool join = false;
				if ((n == WC_MidLetter || n == WC_MidNumLet) && last == WC_Letter && nn == WC_Letter) join = true;
				if ((n == WC_MidNum || n == WC_MidNumLet) && last == WC_Digit && nn == WC_Digit) join = true;
				if (join) { k += 2; last = nn; continue; }
			}
			break;
		}
		out.push_back({cs[start].b, cs[k - 1].e});
	}
	return out;
}

std::vector<Span> paragraphSpans(const std::string& s)
{
	std::vector<Span> out;
	size_t start = 0;
	size_t i = 0;
	while (i < s.size()) {
		size_t len;
		char32_t c = decodeAt(s, i, &len);
		if (c == '\r' || c == '\n' || c == 0x2028 || c == 0x2029) {
			out.push_back({start, i});
			i += len;
			if (c == '\r' && i < s.size() && s[i] == '\n') i++;
			start = i;
			continue;
		}
		i += len;
	}
	if (!s.empty())
		out.push_back({start, s.size()});
	return out;
}

// ---- comparison ----

struct Key {
	char32_t base;     // primary key: folded, diacritic-free character
	char32_t full;     // the character with case folded but diacritics kept
	char32_t orig;
	size_t b, e;       // byte range in the original
};

static std::vector<Key> keys(const std::string& s, unsigned flags)
{
	std::vector<Key> out;
	for (size_t i = 0; i < s.size();) {
		size_t len;
		char32_t c = decodeAt(s, i, &len);
		size_t b = i;
		i += len;
		if (!(flags & kConsiderWhiteSpace) && isSpaceChar(c)) continue;
		if (!(flags & kConsiderHyphens) && isHyphenChar(c)) continue;
		if (!(flags & kConsiderPunctuation) && isPunctChar(c)) continue;
		if (!(flags & kConsiderDiacriticals) && isCombining(c)) continue;
		char32_t full = (flags & kConsiderCase) ? c : simpleLower(c);
		char32_t base = stripDiacritic(simpleLower(c));
		if (!(flags & kConsiderDiacriticals))
			full = (flags & kConsiderCase) ? stripDiacritic(c) : base;
		out.push_back({base, full, c, b, i});
	}
	return out;
}

static int charGroup(char32_t c)
{
	if (isSpaceChar(c)) return 0;
	if (isCombining(c)) return 0;
	if (isPunctChar(c) || isHyphenChar(c)) return 1;
	if (isDigitChar(c)) return 3;
	if (isLetterChar(c)) return 4;
	return 2;
}

static int cmpPrimary(char32_t a, char32_t b)
{
	int ga = charGroup(a), gb = charGroup(b);
	if (ga != gb) return ga < gb ? -1 : 1;
	if (a != b) return a < b ? -1 : 1;
	return 0;
}

static bool numericRun(const std::vector<Key>& k, size_t i, size_t* end, double* value)
{
	if (i >= k.size() || !isDigitChar(k[i].orig)) return false;
	double v = 0;
	size_t j = i;
	while (j < k.size() && isDigitChar(k[j].orig)) { v = v * 10 + (k[j].orig - '0'); j++; }
	*end = j;
	*value = v;
	return true;
}

int compareText(const std::string& a, const std::string& b, unsigned flags)
{
	std::vector<Key> ka = keys(a, flags), kb = keys(b, flags);
	// primary pass
	size_t i = 0, j = 0;
	while (i < ka.size() && j < kb.size()) {
		if (flags & kConsiderNumericStrings) {
			size_t ei, ej;
			double va, vb;
			if (numericRun(ka, i, &ei, &va) && numericRun(kb, j, &ej, &vb)) {
				if (va != vb) return va < vb ? -1 : 1;
				i = ei; j = ej;
				continue;
			}
		}
		int c = cmpPrimary(ka[i].base, kb[j].base);
		if (c) return c;
		i++; j++;
	}
	if (i < ka.size()) return 1;
	if (j < kb.size()) return -1;
	if (ka.size() != kb.size()) return ka.size() < kb.size() ? -1 : 1;
	// secondary: diacritics
	if (flags & kConsiderDiacriticals) {
		for (size_t k = 0; k < ka.size(); k++) {
			char32_t x = simpleLower(ka[k].full), y = simpleLower(kb[k].full);
			if (x != y) return x < y ? -1 : 1;
		}
	}
	// tertiary: case, lower case first
	if (flags & kConsiderCase) {
		for (size_t k = 0; k < ka.size(); k++) {
			bool ua = isUpper(ka[k].orig), ub = isUpper(kb[k].orig);
			if (ua != ub) return ua ? 1 : -1;
		}
	}
	return 0;
}

bool textEquals(const std::string& a, const std::string& b, unsigned flags)
{
	std::vector<Key> ka = keys(a, flags), kb = keys(b, flags);
	if (ka.size() != kb.size()) {
		if (!(flags & kConsiderNumericStrings)) return false;
		return compareText(a, b, flags) == 0;
	}
	for (size_t k = 0; k < ka.size(); k++)
		if (ka[k].full != kb[k].full) return false;
	return true;
}

size_t findText(const std::string& hay, const std::string& needle, unsigned flags, size_t from, size_t* matchEnd)
{
	std::vector<Key> kh = keys(hay, flags), kn = keys(needle, flags);
	if (kn.empty()) {
		if (matchEnd) *matchEnd = from;
		return std::string::npos;
	}
	for (size_t i = 0; i + kn.size() <= kh.size(); i++) {
		if (kh[i].b < from) continue;
		bool ok = true;
		for (size_t k = 0; k < kn.size(); k++)
			if (kh[i + k].full != kn[k].full) { ok = false; break; }
		if (ok) {
			if (matchEnd) *matchEnd = kh[i + kn.size() - 1].e;
			return kh[i].b;
		}
	}
	return std::string::npos;
}

bool textStartsWith(const std::string& hay, const std::string& needle, unsigned flags)
{
	std::vector<Key> kh = keys(hay, flags), kn = keys(needle, flags);
	if (kn.size() > kh.size()) return false;
	for (size_t k = 0; k < kn.size(); k++)
		if (kh[k].full != kn[k].full) return false;
	return true;
}

bool textEndsWith(const std::string& hay, const std::string& needle, unsigned flags)
{
	std::vector<Key> kh = keys(hay, flags), kn = keys(needle, flags);
	if (kn.size() > kh.size()) return false;
	size_t off = kh.size() - kn.size();
	for (size_t k = 0; k < kn.size(); k++)
		if (kh[off + k].full != kn[k].full) return false;
	return true;
}

} // namespace as
