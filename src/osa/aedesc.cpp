// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later

#include "aedesc.h"
#include "../core/text.h"
#include "../core/value.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace as {
namespace osa {

namespace {

std::u16string toUTF16(const std::string& utf8)
{
	std::u16string out;
	for (char32_t c : utf8Decode(utf8)) {
		if (c >= 0x10000) {
			c -= 0x10000;
			out += char16_t(0xD800 + (c >> 10));
			out += char16_t(0xDC00 + (c & 0x3FF));
		} else {
			out += char16_t(c);
		}
	}
	return out;
}

std::string fromUTF16(const char16_t* p, size_t n)
{
	std::u32string u;
	for (size_t k = 0; k < n; k++) {
		char32_t c = p[k];
		if (c >= 0xD800 && c < 0xDC00 && k + 1 < n && p[k + 1] >= 0xDC00 && p[k + 1] < 0xE000) {
			c = 0x10000 + ((c - 0xD800) << 10) + (p[k + 1] - 0xDC00);
			k++;
		}
		u += c;
	}
	return utf8Encode(u);
}

std::string descBytes(const AEDesc* d)
{
	Size n = AEGetDescDataSize(d);
	std::string out(size_t(n > 0 ? n : 0), '\0');
	if (n > 0) AEGetDescData(d, &out[0], n);
	return out;
}

std::string fourCCText(FourCC c)
{
	std::string s(4, ' ');
	for (int k = 0; k < 4; k++) s[k] = char((c >> (24 - 8 * k)) & 0xFF);
	return s;
}

FourCC parseFourCC(const std::string& s)
{
	FourCC c = 0;
	for (int k = 0; k < 4; k++) c = (c << 8) | uint8_t(k < int(s.size()) ? s[k] : ' ');
	return c;
}

int hexDigit(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

std::string fileURL(const std::string& path)
{
	static const char* hex = "0123456789ABCDEF";
	std::string out = "file://";
	for (unsigned char c : path) {
		if (isalnum(c) || strchr("/-._~!$&'()*+,;=:@", c)) out += char(c);
		else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
	}
	return out;
}

std::string pathOfURL(const std::string& url)
{
	std::string s = url.compare(0, 7, "file://") == 0 ? url.substr(7) : url;
	if (s.compare(0, 9, "localhost") == 0) s = s.substr(9);
	std::string out;
	for (size_t k = 0; k < s.size(); k++) {
		if (s[k] == '%' && k + 2 < s.size() && hexDigit(s[k + 1]) >= 0 && hexDigit(s[k + 2]) >= 0) {
			out += char(hexDigit(s[k + 1]) * 16 + hexDigit(s[k + 2]));
			k += 2;
		} else {
			out += s[k];
		}
	}
	if (out.size() > 1 && out.back() == '/') out.pop_back();
	return out;
}

template <typename T>
OSAError scalar(DescType type, T v, AEDesc* result)
{
	return AECreateDesc(type, &v, sizeof v, result);
}

} // namespace

OSAError makeTextDesc(const std::string& utf8, DescType type, AEDesc* result)
{
	if (type == typeUTF8Text || type == typeChar)
		return AECreateDesc(type, utf8.data(), Size(utf8.size()), result);
	std::u16string u = toUTF16(utf8);
	return AECreateDesc(typeUnicodeText, u.data(), Size(u.size() * sizeof(char16_t)), result);
}

bool textOf(const AEDesc* desc, std::string* utf8)
{
	if (desc->descriptorType == typeUnicodeText) {
		std::string b = descBytes(desc);
		std::vector<char16_t> u(b.size() / 2);
		if (!u.empty()) memcpy(u.data(), b.data(), u.size() * 2);
		size_t start = !u.empty() && u[0] == 0xFEFF ? 1 : 0; // a byte order mark is not part of the text
		*utf8 = fromUTF16(u.data() + start, u.size() - start);
		return true;
	}
	if (desc->descriptorType == typeUTF8Text || desc->descriptorType == typeChar) {
		*utf8 = descBytes(desc);
		return true;
	}
	return false;
}

OSAError valueToDesc(const Value& v, AEDesc* result)
{
	AEInitializeDesc(result);
	switch (v.type) {
		case VT::Integer: return scalar<SInt32>(typeSInt32, SInt32(v.i), result);
		case VT::Real: return scalar<double>(typeIEEE64BitFloatingPoint, v.r, result);
		case VT::Text: return makeTextDesc(v.str(), typeUnicodeText, result);
		case VT::Boolean: return scalar<Boolean>(typeBoolean, Boolean(v.i ? 1 : 0), result);
		case VT::Date: return scalar<SInt64>(typeLongDateTime, SInt64(std::floor(*v.d)), result);
		case VT::Class: return scalar<FourCharCode>(typeType, FourCharCode(v.i), result);
		case VT::Constant: return scalar<FourCharCode>(typeEnumerated, FourCharCode(v.i), result);
		case VT::Missing: return scalar<FourCharCode>(typeType, cMissingValue, result);
		case VT::Null: return AECreateDesc(typeNull, nullptr, 0, result);
		case VT::File: case VT::Alias: {
			std::string url = fileURL(v.str());
			return AECreateDesc(typeFileURL, url.data(), Size(url.size()), result);
		}
		case VT::Data: {
			// «data TTTThexdigits»
			const std::string& s = v.str();
			std::string bytes;
			for (size_t k = 4; k + 1 < s.size(); k += 2) {
				int hi = hexDigit(s[k]), lo = hexDigit(s[k + 1]);
				if (hi < 0 || lo < 0) return errOSACantCoerce;
				bytes += char(hi * 16 + lo);
			}
			return AECreateDesc(parseFourCC(s), bytes.data(), Size(bytes.size()), result);
		}
		case VT::List: {
			OSAError err = AECreateList(nullptr, 0, false, result);
			if (err) return err;
			for (const Value& item : v.list->items) {
				AEDesc d;
				err = valueToDesc(item, &d);
				if (!err) err = AEPutDesc(result, 0, &d);
				AEDisposeDesc(&d);
				if (err) { AEDisposeDesc(result); return err; }
			}
			return noErr;
		}
		case VT::Record: {
			OSAError err = AECreateList(nullptr, 0, true, result);
			if (err) return err;
			AEDesc user;
			AEInitializeDesc(&user);
			bool haveUser = false;
			for (auto& f : v.rec->fields) {
				AEDesc d;
				err = valueToDesc(f.second, &d);
				if (err) break;
				if (f.first.code) {
					err = AEPutParamDesc(result, f.first.code, &d);
				} else {
					// user-defined labels go into the usrf list as label, value pairs
					if (!haveUser) { err = AECreateList(nullptr, 0, false, &user); haveUser = !err; }
					AEDesc label;
					if (!err) err = makeTextDesc(f.first.label, typeUnicodeText, &label);
					if (!err) { err = AEPutDesc(&user, 0, &label); AEDisposeDesc(&label); }
					if (!err) err = AEPutDesc(&user, 0, &d);
				}
				AEDisposeDesc(&d);
				if (err) break;
			}
			if (!err && haveUser) err = AEPutParamDesc(result, keyASUserRecordFields, &user);
			AEDisposeDesc(&user);
			if (err) AEDisposeDesc(result);
			return err;
		}
		case VT::Script:
			return AECreateDesc(typeScript, nullptr, 0, result);
		case VT::Reference: case VT::Handler: case VT::Application:
			return errOSACantCoerce;
	}
	return errOSACantCoerce;
}

OSAError descToValue(const AEDesc* desc, Value* result)
{
	DescType t = desc->descriptorType;
	std::string b = descBytes(desc);
	auto as = [&](auto zero) {
		decltype(zero) v = zero;
		if (b.size() >= sizeof v) memcpy(&v, b.data(), sizeof v);
		return v;
	};
	auto integral = [&](long long n) {
		*result = (n >= kMinInt && n <= kMaxInt) ? Value::integer(n) : Value::real(double(n));
	};
	std::string text;
	if (textOf(desc, &text)) { *result = Value::text(text); return noErr; }
	if (t == typeBoolean) { *result = Value::boolean(as(Boolean(0)) != 0); return noErr; }
	if (t == typeTrue || t == typeFalse) { *result = Value::boolean(t == typeTrue); return noErr; }
	if (t == typeSInt16) { integral(as(SInt16(0))); return noErr; }
	if (t == typeSInt32) { integral(as(SInt32(0))); return noErr; }
	if (t == typeUInt32) { integral(as(UInt32(0))); return noErr; }
	if (t == typeSInt64) { integral(as(SInt64(0))); return noErr; }
	if (t == typeIEEE64BitFloatingPoint) { *result = Value::real(as(double(0))); return noErr; }
	if (t == typeIEEE32BitFloatingPoint) { *result = Value::real(double(as(float(0)))); return noErr; }
	if (t == typeLongDateTime) { *result = Value::date(double(as(SInt64(0)))); return noErr; }
	if (t == typeType) {
		FourCharCode c = as(FourCharCode(0));
		*result = c == cMissingValue ? Value::missing() : Value::cls(c);
		return noErr;
	}
	if (t == typeEnumerated) { *result = Value::constant(as(FourCharCode(0))); return noErr; }
	if (t == typeNull) { *result = Value::null(); return noErr; }
	if (t == typeFileURL) { *result = Value::file(VT::File, pathOfURL(b)); return noErr; }
	if (t == typeAEList || t == typeAERecord) {
		long n = 0;
		OSAError err = AECountItems(desc, &n);
		if (err) return err;
		Value out = t == typeAEList ? Value::newList() : Value::newRecord();
		for (long k = 1; k <= n; k++) {
			AEKeyword key = 0;
			AEDesc item;
			err = AEGetNthDesc(desc, k, typeWildCard, &key, &item);
			if (err) return err;
			if (t == typeAERecord && key == keyASUserRecordFields) {
				long m = 0;
				AECountItems(&item, &m);
				for (long j = 1; j + 1 <= m; j += 2) {
					AEDesc label, value;
					AEKeyword ignored;
					std::string name;
					Value v;
					if (!AEGetNthDesc(&item, j, typeWildCard, &ignored, &label)) {
						textOf(&label, &name);
						AEDisposeDesc(&label);
					}
					if (!AEGetNthDesc(&item, j + 1, typeWildCard, &ignored, &value)) {
						err = descToValue(&value, &v);
						AEDisposeDesc(&value);
					}
					if (err) break;
					RecordKey rk;
					rk.label = name;
					out.rec->fields.push_back({rk, v});
				}
				AEDisposeDesc(&item);
				if (err) return err;
				continue;
			}
			Value v;
			err = descToValue(&item, &v);
			AEDisposeDesc(&item);
			if (err) return err;
			if (t == typeAEList) {
				out.list->items.push_back(v);
			} else {
				RecordKey rk;
				rk.code = key;
				out.rec->fields.push_back({rk, v});
			}
		}
		*result = out;
		return noErr;
	}
	// anything else is kept as raw data
	static const char* hex = "0123456789ABCDEF";
	std::string s = fourCCText(t);
	for (unsigned char c : b) { s += hex[c >> 4]; s += hex[c & 15]; }
	Value v;
	v.type = VT::Data;
	v.s = std::make_shared<const std::string>(s);
	*result = v;
	return noErr;
}

} // namespace osa
} // namespace as
