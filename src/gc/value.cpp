#include "value.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../net/wire.hpp"

namespace gc {

namespace {

struct Encoder {
   const Limits& lim;
   size_t items = 0;
   bool ok = true;

   void put_u8(std::vector<uint8_t>& o, uint8_t v) { o.push_back(v); }
   void put_u16(std::vector<uint8_t>& o, uint16_t v)
   {
      o.push_back((uint8_t)v);
      o.push_back((uint8_t)(v >> 8));
   }
   void put_u32(std::vector<uint8_t>& o, uint32_t v)
   {
      for (int i = 0; i < 4; i++) o.push_back((uint8_t)(v >> (8 * i)));
   }

   void value(const Value& v, std::vector<uint8_t>& o, size_t depth)
   {
      if (!ok) return;
      if (++items > lim.max_items || o.size() > lim.max_bytes) {
         ok = false;
         return;
      }
      put_u8(o, (uint8_t)v.kind);
      switch (v.kind) {
      case Value::Kind::Nil:
      case Value::Kind::False:
      case Value::Kind::True:
         break;
      case Value::Kind::Number: {
         if (!std::isfinite(v.number)) {
            ok = false;
            return;
         }
         uint32_t bits;
         memcpy(&bits, &v.number, 4);
         put_u32(o, bits);
         break;
      }
      case Value::Kind::String:
         if (v.str.size() > lim.max_string) {
            ok = false;
            return;
         }
         put_u16(o, (uint16_t)v.str.size());
         o.insert(o.end(), v.str.begin(), v.str.end());
         break;
      case Value::Kind::Table: {
         if (depth >= lim.max_depth) {
            ok = false;
            return;
         }
         // Encode each entry on its own, then write them sorted by key bytes.
         std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> parts;
         parts.reserve(v.entries.size());
         for (const auto& [k, val] : v.entries) {
            if (k.kind != Value::Kind::Number && k.kind != Value::Kind::String) {
               ok = false;
               return;
            }
            if (val.kind == Value::Kind::Nil) continue; // a nil value means "no entry"
            std::vector<uint8_t> kb, vb;
            value(k, kb, depth + 1);
            value(val, vb, depth + 1);
            if (!ok) return;
            parts.emplace_back(std::move(kb), std::move(vb));
         }
         std::sort(parts.begin(), parts.end());
         for (size_t i = 1; i < parts.size(); i++)
            if (parts[i].first == parts[i - 1].first) { // the same key twice
               ok = false;
               return;
            }
         put_u32(o, (uint32_t)parts.size());
         for (auto& [kb, vb] : parts) {
            o.insert(o.end(), kb.begin(), kb.end());
            o.insert(o.end(), vb.begin(), vb.end());
         }
         break;
      }
      default:
         ok = false;
      }
   }
};

struct Decoder {
   const Limits& lim;
   wire::Reader r;
   size_t items = 0;

   bool value(Value& v, size_t depth)
   {
      if (++items > lim.max_items) return false;
      const uint8_t tag = r.u8();
      if (!r.ok()) return false;
      switch ((Value::Kind)tag) {
      case Value::Kind::Nil:
      case Value::Kind::False:
      case Value::Kind::True:
         v.kind = (Value::Kind)tag;
         return true;
      case Value::Kind::Number: {
         const uint32_t bits = r.u32();
         if (!r.ok()) return false;
         v.kind = Value::Kind::Number;
         memcpy(&v.number, &bits, 4);
         return std::isfinite(v.number);
      }
      case Value::Kind::String:
         v.kind = Value::Kind::String;
         v.str = r.str(lim.max_string);
         return r.ok();
      case Value::Kind::Table: {
         if (depth >= lim.max_depth) return false;
         const uint32_t count = r.u32();
         if (!r.ok() || count > lim.max_items - items) return false;
         v.kind = Value::Kind::Table;
         v.entries.clear();
         v.entries.reserve(count < 4096 ? count : 4096);
         for (uint32_t i = 0; i < count; i++) {
            Value k, val;
            if (!value(k, depth + 1) || !value(val, depth + 1)) return false;
            if (k.kind != Value::Kind::Number && k.kind != Value::Kind::String) return false;
            if (val.kind == Value::Kind::Nil) return false;
            v.entries.push_back(Entry{std::move(k), std::move(val)});
         }
         return true;
      }
      default:
         return false;
      }
   }
};

} // namespace

bool encode(const Value& v, std::vector<uint8_t>& out, const Limits& limits)
{
   Encoder e{limits};
   out.clear();
   e.value(v, out, 0);
   return e.ok && out.size() <= limits.max_bytes;
}

bool decode(const uint8_t* data, size_t size, Value& out, const Limits& limits)
{
   if (size > limits.max_bytes) return false;
   Decoder d{limits, wire::Reader(data, size)};
   if (!d.value(out, 0)) return false;
   if (!d.r.at_end()) return false;

   // Only canonical bytes are accepted, so two different byte strings can
   // never describe the same galaxy (that would break checksum comparison).
   std::vector<uint8_t> again;
   return encode(out, again, limits) && again.size() == size && memcmp(again.data(), data, size) == 0;
}

uint64_t checksum(const uint8_t* data, size_t size)
{
   uint64_t h = 1469598103934665603ull;
   for (size_t i = 0; i < size; i++) {
      h ^= data[i];
      h *= 1099511628211ull;
   }
   return h;
}

} // namespace gc
