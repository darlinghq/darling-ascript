// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later

#include "store.h"

#include <cstring>

namespace as {
namespace osa {

namespace {

const char kMagic[4] = {'d', 'a', 's', 'c'};
const uint16_t kVersion = 1;
// The trailer that ends OSA generic storage data, as seen at the end of files
// written by osacompile: the component subtype, a version, the trailer length and
// a fixed marker.  See docs/SCPT.md.
// Data of odd length gets a padding byte before the trailer, whose length is then
// 13 (as OSAAddStorageType does; storage type calls recognize a trailer only in
// data of even length).
const char kTrailer[12] = {'a', 's', 'c', 'r', 0, 1, 0, 12, char(0xfa), char(0xde), char(0xde), char(0xad)};
const size_t kLengthByte = 7;

// The length of the trailer that ends bytes (12, or 13 with the padding byte), or 0
size_t trailerLength(const std::string& bytes)
{
	if (bytes.size() < sizeof kTrailer || bytes.size() % 2) return 0;
	const char* t = bytes.data() + bytes.size() - sizeof kTrailer;
	for (size_t k = 0; k < sizeof kTrailer; k++) {
		if (k != kLengthByte && t[k] != kTrailer[k]) return 0;
	}
	size_t length = uint8_t(t[kLengthByte]);
	return length == 12 || length == 13 ? length : 0;
}
const int kMaxDepth = 200;

class Writer {
public:
	std::string out;

	void u8(uint8_t v) { out += char(v); }
	void u16(uint16_t v) { u8(v >> 8); u8(v & 0xFF); }
	void u32(uint32_t v) { u16(v >> 16); u16(v & 0xFFFF); }
	void i64(int64_t v) { u32(uint32_t(uint64_t(v) >> 32)); u32(uint32_t(uint64_t(v))); }
	void f64(double d) { uint64_t b; memcpy(&b, &d, 8); i64(int64_t(b)); }
	void str(const std::string& s) { u32(uint32_t(s.size())); out += s; }

	void value(const Value& v)
	{
		switch (v.type) {
			case VT::Integer: u8('i'); i64(v.i); break;
			case VT::Real: u8('r'); f64(v.r); break;
			case VT::Text: u8('t'); str(v.str()); break;
			case VT::Boolean: u8('b'); u8(v.i ? 1 : 0); break;
			case VT::Date: u8('d'); f64(*v.d); break;
			case VT::Class: u8('c'); u32(uint32_t(v.i)); break;
			case VT::Constant: u8('k'); u32(uint32_t(v.i)); break;
			case VT::Missing: u8('m'); break;
			case VT::Null: u8('n'); break;
			case VT::File: u8('f'); str(v.str()); break;
			case VT::Alias: u8('a'); str(v.str()); break;
			case VT::Application: u8('p'); str(v.str()); break;
			case VT::Data: u8('x'); str(v.str()); break;
			case VT::List:
				u8('l');
				u32(uint32_t(v.list->items.size()));
				for (auto& x : v.list->items) value(x);
				break;
			case VT::Record:
				u8('R');
				u32(uint32_t(v.rec->fields.size()));
				for (auto& f : v.rec->fields) {
					u32(f.first.code);
					str(f.first.label);
					value(f.second);
				}
				break;
			default:
				// saveState leaves out values without a stored form
				u8('m');
				break;
		}
	}

	void state(const SavedState& st)
	{
		u32(uint32_t(st.entries.size()));
		for (auto& e : st.entries) {
			u8(uint8_t(e.kind));
			u8(e.global ? 1 : 0);
			str(e.name);
			switch (e.kind) {
				case SavedState::Entry::Plain: value(e.value); break;
				case SavedState::Entry::Script: state(e.script ? *e.script : SavedState()); break;
				case SavedState::Entry::HandlerRef: case SavedState::Entry::ScriptRef: str(e.ref); break;
			}
		}
	}
};

class Reader {
public:
	Reader(const std::string& b, size_t end) : b_(b), end_(end) {}
	bool ok = true;

	uint8_t u8()
	{
		if (pos_ >= end_) { ok = false; return 0; }
		return uint8_t(b_[pos_++]);
	}
	uint16_t u16() { uint16_t h = u8(); return uint16_t(h << 8 | u8()); }
	uint32_t u32() { uint32_t h = u16(); return h << 16 | u16(); }
	int64_t i64() { uint64_t h = u32(); return int64_t(h << 32 | u32()); }
	double f64() { int64_t b = i64(); double d; memcpy(&d, &b, 8); return d; }
	std::string str()
	{
		uint32_t n = u32();
		if (!ok || n > end_ - pos_) { ok = false; return std::string(); }
		std::string s = b_.substr(pos_, n);
		pos_ += n;
		return s;
	}
	bool atEnd() const { return pos_ == end_; }

	Value value(int depth)
	{
		if (depth > kMaxDepth) { ok = false; return Value(); }
		switch (u8()) {
			case 'i': return Value::integer(i64());
			case 'r': return Value::real(f64());
			case 't': return Value::text(str());
			case 'b': return Value::boolean(u8() != 0);
			case 'd': return Value::date(f64());
			case 'c': return Value::cls(u32());
			case 'k': return Value::constant(u32());
			case 'm': return Value::missing();
			case 'n': return Value::null();
			case 'f': return Value::file(VT::File, str());
			case 'a': return Value::file(VT::Alias, str());
			case 'p': return Value::application(str());
			case 'x': {
				Value v;
				v.type = VT::Data;
				v.s = std::make_shared<const std::string>(str());
				return v;
			}
			case 'l': {
				uint32_t n = u32();
				Value l = Value::newList();
				for (uint32_t k = 0; k < n && ok; k++) l.list->items.push_back(value(depth + 1));
				return l;
			}
			case 'R': {
				uint32_t n = u32();
				Value r = Value::newRecord();
				for (uint32_t k = 0; k < n && ok; k++) {
					RecordKey key;
					key.code = u32();
					key.label = str();
					Value v = value(depth + 1);
					r.rec->fields.push_back({key, v});
				}
				return r;
			}
			default:
				ok = false;
				return Value();
		}
	}

	void state(SavedState& st, int depth)
	{
		if (depth > kMaxDepth) { ok = false; return; }
		uint32_t n = u32();
		for (uint32_t k = 0; k < n && ok; k++) {
			SavedState::Entry e;
			uint8_t kind = u8();
			if (kind > SavedState::Entry::ScriptRef) { ok = false; return; }
			e.kind = SavedState::Entry::Kind(kind);
			e.global = u8() != 0;
			e.name = str();
			switch (e.kind) {
				case SavedState::Entry::Plain: e.value = value(depth + 1); break;
				case SavedState::Entry::Script:
					e.script = std::make_shared<SavedState>();
					state(*e.script, depth + 1);
					break;
				case SavedState::Entry::HandlerRef: case SavedState::Entry::ScriptRef: e.ref = str(); break;
			}
			st.entries.push_back(e);
		}
	}

private:
	const std::string& b_;
	size_t pos_ = 0, end_;
};

} // namespace

std::string encodeStoredScript(const StoredScript& s)
{
	Writer w;
	w.out.append(kMagic, 4);
	w.u16(kVersion);
	w.u16(s.flags);
	w.u32(uint32_t(s.sources.size()));
	for (auto& src : s.sources) w.str(src);
	w.state(s.state);
	bool pad = w.out.size() % 2;
	if (pad) w.out += '\0';
	w.out.append(kTrailer, sizeof kTrailer);
	if (pad) w.out[w.out.size() - sizeof kTrailer + kLengthByte] = 13;
	return w.out;
}

bool isStoredScript(const std::string& bytes)
{
	size_t length = trailerLength(bytes);
	return length && bytes.size() >= 8 + length && memcmp(bytes.data(), kMagic, 4) == 0;
}

bool decodeStoredScript(const std::string& bytes, StoredScript* out)
{
	if (!isStoredScript(bytes)) return false;
	Reader r(bytes, bytes.size() - trailerLength(bytes));
	for (int k = 0; k < 4; k++) r.u8();
	if (r.u16() != kVersion) return false;
	StoredScript s;
	s.flags = r.u16();
	uint32_t n = r.u32();
	for (uint32_t k = 0; k < n && r.ok; k++) s.sources.push_back(r.str());
	r.state(s.state, 0);
	if (!r.ok || !r.atEnd() || s.sources.empty()) return false;
	*out = std::move(s);
	return true;
}

} // namespace osa
} // namespace as
