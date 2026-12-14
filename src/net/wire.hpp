#pragma once

// The mod's network message format, and the only code that reads bytes
// received from other players.
//
// Security rules (see the Security table in the plan):
//   - every read goes through Reader, which checks bounds on every call
//   - every message has a hard size limit, checked before anything is stored
//   - every message type has a strict decoder: wrong sizes, unknown types,
//     bad strings or leftover bytes reject the whole message
//   - the sender is never in the message; it comes from the connection
//   - received data is only ever data: never Lua code, never a format string,
//     never a file path
//
// Wire layout, little-endian:
//   u8  protocol version (GCT_PROTOCOL_VERSION)
//   u8  message type
//   u16 payload length
//   u32 sequence number (per sender, starts at 1, +1 per message)
//   u32 session ID (0 until Phase 5 gives each campaign its own)
//   payload (payload length bytes)

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace wire {

constexpr size_t kHeaderSize = 12;
constexpr size_t kMaxPayload = 32 * 1024;
constexpr size_t kMaxMessage = kHeaderSize + kMaxPayload;

constexpr size_t kMaxVersionText = 32;
constexpr size_t kMaxText = 4096;
constexpr size_t kMaxSnapshotChunk = 30000;
constexpr size_t kMaxSnapshot = 1 << 20; // a whole galaxy, all chunks together
constexpr size_t kMaxControl = 8192;     // one turn or action message

enum class Type : uint8_t {
   Hello = 1,   // first message both ways: protocol and mod version
   Ping = 2,    // asks for a Pong with the same id and time
   Pong = 3,
   TestSeq = 4, // numbered test messages, checked for order
   Text = 5,    // text for Lua (Phase 4 tests; chat comes in Phase 11)
   Bye = 6,     // leaving on purpose
   Snapshot = 7, // host to players: one chunk of the whole galaxy state
   Control = 8,  // turn state, action requests and results (a gc::Value)
};

const char* type_name(uint8_t type);

struct Header {
   uint8_t version = 0;
   uint8_t type = 0;
   uint16_t length = 0;
   uint32_t seq = 0;
   uint32_t session = 0;
};

enum class Error {
   None,
   TooShort,    // fewer bytes than a header
   BadVersion,  // not our protocol version
   TooLong,     // payload length over the limit
   LengthMismatch, // header length does not match the bytes received
   UnknownType,
   BadPayload,  // payload does not decode exactly
};

const char* error_name(Error e);

// Checks only what is needed to find where a message ends in a byte stream:
// version and length. Returns the whole message size, or 0 and sets err.
size_t frame_size(const uint8_t* data, size_t size, Error& err);

// A fully checked message. Only the fields of its type are set.
struct Message {
   Header header;
   uint32_t hello_protocol = 0;
   std::string hello_mod_version;
   uint32_t ping_id = 0;
   uint64_t ping_time_us = 0;
   uint32_t test_n = 0;
   std::string text;
   uint32_t snap_id = 0;      // which snapshot this chunk belongs to
   uint32_t snap_total = 0;   // size of the whole snapshot
   uint32_t snap_offset = 0;  // where this chunk goes
   uint64_t snap_checksum = 0; // gc::checksum of the whole snapshot
   std::string snap_chunk;
   std::string control; // Control: encoded gc::Value, checked by gc_sync
};

// Decodes one whole message (header + payload). Anything malformed returns
// an error and leaves `out` unusable.
Error decode(const uint8_t* data, size_t size, Message& out);

// Builders. Each returns the bytes of one message ready to send.
std::vector<uint8_t> make_hello(uint32_t seq, uint32_t session, uint32_t protocol, const std::string& mod_version);
std::vector<uint8_t> make_ping(uint32_t seq, uint32_t session, uint32_t id, uint64_t time_us);
std::vector<uint8_t> make_pong(uint32_t seq, uint32_t session, uint32_t id, uint64_t time_us);
std::vector<uint8_t> make_test_seq(uint32_t seq, uint32_t session, uint32_t n);
std::vector<uint8_t> make_text(uint32_t seq, uint32_t session, const std::string& text);
std::vector<uint8_t> make_bye(uint32_t seq, uint32_t session);
std::vector<uint8_t> make_control(uint32_t seq, uint32_t session, const std::vector<uint8_t>& value);
std::vector<uint8_t> make_snapshot(uint32_t seq, uint32_t session, uint32_t id, uint32_t total, uint32_t offset,
                                   uint64_t checksum, const uint8_t* chunk, size_t chunk_size);

// Bounds-checked reader. After any failed read, ok() stays false and every
// later read returns zero or empty.
class Reader {
public:
   Reader(const uint8_t* data, size_t size) : data_(data), size_(size) {}
   uint8_t u8();
   uint16_t u16();
   uint32_t u32();
   uint64_t u64();
   // u16 length, then that many bytes. Fails if longer than max_len.
   std::string str(size_t max_len);
   bool ok() const { return ok_; }
   bool at_end() const { return ok_ && pos_ == size_; }

private:
   bool take(size_t n, const uint8_t** out);
   const uint8_t* data_;
   size_t size_;
   size_t pos_ = 0;
   bool ok_ = true;
};

} // namespace wire
