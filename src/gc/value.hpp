#pragma once

// A plain-data copy of Lua values (nil, booleans, numbers, strings, tables),
// and the mod's own strict binary format for them.
//
// This is how Galactic Conquest state travels between players. It is never
// Lua code: the format can only describe data, and the decoder rejects
// anything outside hard limits. (The game's own save format is not used for
// network data, because the game's parser was not written for hostile input.)
//
// Encoding is canonical: table entries are written sorted by key, so the same
// galaxy always gives the same bytes and the same checksum on every machine,
// whatever order Lua happens to store the entries in.
//
// Format, little-endian:
//   u8 tag: 0 nil, 1 false, 2 true, 3 number (f32), 4 string, 5 table
//   number: 4 bytes IEEE float (Lua numbers are floats in this game)
//   string: u16 length, bytes
//   table:  u32 entry count, then key, value, key, value...
//           keys are numbers or strings only, never nil or NaN

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gc {

struct Entry;

struct Value {
   enum class Kind : uint8_t { Nil = 0, False = 1, True = 2, Number = 3, String = 4, Table = 5 };
   Kind kind = Kind::Nil;
   float number = 0;
   std::string str;
   std::vector<Entry> entries; // Table only

   static Value nil();
   static Value boolean(bool b);
   static Value num(float f);
   static Value string(std::string s);
   static Value table();
};

struct Entry {
   Value key;
   Value value;
};

inline Value Value::nil() { return Value(); }
inline Value Value::boolean(bool b) { Value v; v.kind = b ? Kind::True : Kind::False; return v; }
inline Value Value::num(float f) { Value v; v.kind = Kind::Number; v.number = f; return v; }
inline Value Value::string(std::string s) { Value v; v.kind = Kind::String; v.str = std::move(s); return v; }
inline Value Value::table() { Value v; v.kind = Kind::Table; return v; }

struct Limits {
   size_t max_depth = 12;        // tables inside tables
   size_t max_items = 50000;     // values in total
   size_t max_string = 1024;     // bytes per string
   size_t max_bytes = 1 << 20;   // whole encoding
};

// Writes v canonically. Returns false if it breaks the limits.
bool encode(const Value& v, std::vector<uint8_t>& out, const Limits& limits = {});

// Reads exactly one value that fills all of data. False on anything malformed.
bool decode(const uint8_t* data, size_t size, Value& out, const Limits& limits = {});

// 64-bit FNV-1a of the bytes. Not for security, only for "do we match".
uint64_t checksum(const uint8_t* data, size_t size);

} // namespace gc
