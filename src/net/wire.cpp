#include "wire.hpp"

#include <cstring>

#include "../gct/version.hpp"

namespace wire {

const char* type_name(uint8_t type)
{
   switch ((Type)type) {
   case Type::Hello: return "Hello";
   case Type::Ping: return "Ping";
   case Type::Pong: return "Pong";
   case Type::TestSeq: return "TestSeq";
   case Type::Text: return "Text";
   case Type::Bye: return "Bye";
   case Type::Snapshot: return "Snapshot";
   case Type::Control: return "Control";
   }
   return "unknown";
}

const char* error_name(Error e)
{
   switch (e) {
   case Error::None: return "none";
   case Error::TooShort: return "shorter than a header";
   case Error::BadVersion: return "wrong protocol version";
   case Error::TooLong: return "payload over the size limit";
   case Error::LengthMismatch: return "length field does not match the data";
   case Error::UnknownType: return "unknown message type";
   case Error::BadPayload: return "payload does not match its type";
   }
   return "?";
}

// ---- Reader ----------------------------------------------------------------

bool Reader::take(size_t n, const uint8_t** out)
{
   if (!ok_ || n > size_ - pos_) {
      ok_ = false;
      return false;
   }
   *out = data_ + pos_;
   pos_ += n;
   return true;
}

uint8_t Reader::u8()
{
   const uint8_t* p;
   return take(1, &p) ? p[0] : 0;
}

uint16_t Reader::u16()
{
   const uint8_t* p;
   return take(2, &p) ? (uint16_t)(p[0] | (p[1] << 8)) : 0;
}

uint32_t Reader::u32()
{
   const uint8_t* p;
   if (!take(4, &p)) return 0;
   return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint64_t Reader::u64()
{
   uint64_t lo = u32();
   uint64_t hi = u32();
   return ok_ ? (lo | (hi << 32)) : 0;
}

std::string Reader::str(size_t max_len)
{
   const uint16_t len = u16();
   if (!ok_ || len > max_len) {
      ok_ = false;
      return {};
   }
   const uint8_t* p;
   if (!take(len, &p)) return {};
   return std::string((const char*)p, len);
}

// ---- Writer ----------------------------------------------------------------

namespace {

class Writer {
public:
   Writer(Type type, uint32_t seq, uint32_t session)
   {
      out_.reserve(64);
      u8(GCT_PROTOCOL_VERSION);
      u8((uint8_t)type);
      u16(0); // payload length, filled in by finish()
      u32(seq);
      u32(session);
   }
   void u8(uint8_t v) { out_.push_back(v); }
   void u16(uint16_t v)
   {
      out_.push_back((uint8_t)v);
      out_.push_back((uint8_t)(v >> 8));
   }
   void u32(uint32_t v)
   {
      for (int i = 0; i < 4; i++) out_.push_back((uint8_t)(v >> (8 * i)));
   }
   void u64(uint64_t v)
   {
      u32((uint32_t)v);
      u32((uint32_t)(v >> 32));
   }
   // Strings over max_len are cut, never sent long.
   void str(const std::string& s, size_t max_len)
   {
      const size_t n = s.size() < max_len ? s.size() : max_len;
      u16((uint16_t)n);
      out_.insert(out_.end(), s.begin(), s.begin() + n);
   }
   std::vector<uint8_t> finish()
   {
      const size_t payload = out_.size() - kHeaderSize;
      out_[2] = (uint8_t)payload;
      out_[3] = (uint8_t)(payload >> 8);
      return std::move(out_);
   }

private:
   std::vector<uint8_t> out_;
};

bool printable_ascii(const std::string& s)
{
   for (unsigned char c : s)
      if (c < 0x20 || c > 0x7E) return false;
   return true;
}

// Text may be UTF-8, but never control characters (newlines, NUL, escapes),
// so it is safe to log and to hand to Lua. Phase 11 adds the full chat filter.
bool no_control_chars(const std::string& s)
{
   for (unsigned char c : s)
      if (c < 0x20 || c == 0x7F) return false;
   return true;
}

} // namespace

std::vector<uint8_t> make_hello(uint32_t seq, uint32_t session, uint32_t protocol, const std::string& mod_version)
{
   Writer w(Type::Hello, seq, session);
   w.u32(protocol);
   w.str(mod_version, kMaxVersionText);
   return w.finish();
}

std::vector<uint8_t> make_ping(uint32_t seq, uint32_t session, uint32_t id, uint64_t time_us)
{
   Writer w(Type::Ping, seq, session);
   w.u32(id);
   w.u64(time_us);
   return w.finish();
}

std::vector<uint8_t> make_pong(uint32_t seq, uint32_t session, uint32_t id, uint64_t time_us)
{
   Writer w(Type::Pong, seq, session);
   w.u32(id);
   w.u64(time_us);
   return w.finish();
}

std::vector<uint8_t> make_test_seq(uint32_t seq, uint32_t session, uint32_t n)
{
   Writer w(Type::TestSeq, seq, session);
   w.u32(n);
   return w.finish();
}

std::vector<uint8_t> make_text(uint32_t seq, uint32_t session, const std::string& text)
{
   Writer w(Type::Text, seq, session);
   w.str(text, kMaxText);
   return w.finish();
}

std::vector<uint8_t> make_bye(uint32_t seq, uint32_t session)
{
   Writer w(Type::Bye, seq, session);
   return w.finish();
}

std::vector<uint8_t> make_control(uint32_t seq, uint32_t session, const std::vector<uint8_t>& value)
{
   Writer w(Type::Control, seq, session);
   w.str(std::string(value.begin(), value.end()), kMaxControl);
   return w.finish();
}

std::vector<uint8_t> make_snapshot(uint32_t seq, uint32_t session, uint32_t id, uint32_t total, uint32_t offset,
                                   uint64_t checksum, const uint8_t* chunk, size_t chunk_size)
{
   Writer w(Type::Snapshot, seq, session);
   w.u32(id);
   w.u32(total);
   w.u32(offset);
   w.u64(checksum);
   w.str(std::string((const char*)chunk, chunk_size), kMaxSnapshotChunk);
   return w.finish();
}

// ---- Decoding --------------------------------------------------------------

size_t frame_size(const uint8_t* data, size_t size, Error& err)
{
   err = Error::None;
   if (size < kHeaderSize) {
      err = Error::TooShort;
      return 0;
   }
   if (data[0] != GCT_PROTOCOL_VERSION) {
      err = Error::BadVersion;
      return 0;
   }
   const size_t payload = (size_t)data[2] | ((size_t)data[3] << 8);
   if (payload > kMaxPayload) {
      err = Error::TooLong;
      return 0;
   }
   return kHeaderSize + payload;
}

Error decode(const uint8_t* data, size_t size, Message& out)
{
   Error err;
   const size_t total = frame_size(data, size, err);
   if (err != Error::None) return err;
   if (total != size) return Error::LengthMismatch;

   Reader r(data, size);
   out.header.version = r.u8();
   out.header.type = r.u8();
   out.header.length = r.u16();
   out.header.seq = r.u32();
   out.header.session = r.u32();

   switch ((Type)out.header.type) {
   case Type::Hello:
      out.hello_protocol = r.u32();
      out.hello_mod_version = r.str(kMaxVersionText);
      if (r.ok() && !printable_ascii(out.hello_mod_version)) return Error::BadPayload;
      break;
   case Type::Ping:
   case Type::Pong:
      out.ping_id = r.u32();
      out.ping_time_us = r.u64();
      break;
   case Type::TestSeq:
      out.test_n = r.u32();
      break;
   case Type::Text:
      out.text = r.str(kMaxText);
      if (r.ok() && !no_control_chars(out.text)) return Error::BadPayload;
      break;
   case Type::Bye:
      break;
   case Type::Control:
      out.control = r.str(kMaxControl);
      if (r.ok() && out.control.empty()) return Error::BadPayload;
      break;
   case Type::Snapshot:
      out.snap_id = r.u32();
      out.snap_total = r.u32();
      out.snap_offset = r.u32();
      out.snap_checksum = r.u64();
      out.snap_chunk = r.str(kMaxSnapshotChunk);
      if (r.ok()) {
         // The chunk must lie inside a snapshot of an allowed size, and only
         // the last chunk may be short of the full chunk size.
         const uint64_t end = (uint64_t)out.snap_offset + out.snap_chunk.size();
         if (out.snap_total == 0 || out.snap_total > kMaxSnapshot || out.snap_chunk.empty() ||
             end > out.snap_total || (out.snap_offset % kMaxSnapshotChunk) != 0 ||
             (end != out.snap_total && out.snap_chunk.size() != kMaxSnapshotChunk))
            return Error::BadPayload;
      }
      break;
   default:
      return Error::UnknownType;
   }

   // Every byte must belong to a field: no short reads, no leftovers.
   return r.at_end() ? Error::None : Error::BadPayload;
}

} // namespace wire
