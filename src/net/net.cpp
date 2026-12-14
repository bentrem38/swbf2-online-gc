#include "net.hpp"

#include <chrono>
#include <deque>
#include <map>
#include <memory>

#include "../gct/log.hpp"
#include "../gct/version.hpp"
#include "../gc/value.hpp"
#include "local_transport.hpp"
#ifdef _WIN32
#include "steam_transport.hpp"
#endif
#include "wire.hpp"

namespace {

// ---- Limits --------------------------------------------------------------------
// Generous enough for a 10,000-message burst, low enough to stop a flood.
constexpr double kMsgBurst = 20000, kMsgPerSec = 2000;
constexpr double kByteBurst = 4.0 * 1024 * 1024, kBytesPerSec = 512.0 * 1024;
constexpr int kMaxMalformed = 20;    // broken messages before a peer is dropped
constexpr size_t kMaxEvents = 1024;  // Lua events waiting at once

uint64_t now_us()
{
   using namespace std::chrono;
   return (uint64_t)duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

struct Bucket {
   double tokens, cap, rate;
   uint64_t last;
   Bucket(double c, double r) : tokens(c), cap(c), rate(r), last(now_us()) {}
   bool take(double n)
   {
      const uint64_t t = now_us();
      tokens += (double)(t - last) / 1e6 * rate;
      if (tokens > cap) tokens = cap;
      last = t;
      if (tokens < n) return false;
      tokens -= n;
      return true;
   }
};

struct Peer {
   bool hello_done = false;
   uint32_t out_seq = 0;  // last sequence number we sent
   uint32_t in_seq = 0;   // last valid sequence number we received
   int malformed = 0;
   Bucket msgs{kMsgBurst, kMsgPerSec};
   Bucket bytes{kByteBurst, kBytesPerSec};
   uint32_t next_ping_id = 1;
   uint32_t test_expected = 1;
   uint32_t test_count = 0;
   bool test_out_of_order = false;
   bool kicked = false; // waiting for the transport to close it
   // Snapshot being received from the host.
   uint32_t snap_id = 0;
   uint64_t snap_checksum = 0;
   uint32_t snap_total = 0;
   std::vector<uint8_t> snap_buf;
};

NetSettings g_settings;
std::unique_ptr<Transport> g_transport;
std::map<PeerId, Peer> g_peers;
std::deque<NetEvent> g_events;
uint32_t g_session = 0; // set per campaign in Phase 5
std::vector<uint8_t> g_host_snapshot; // host: the latest galaxy
uint64_t g_host_snapshot_checksum = 0;
uint32_t g_host_snapshot_id = 0;
SnapshotHandler g_snapshot_handler = nullptr;
ControlHandler g_control_handler = nullptr;



void push_event(NetEvent::Kind kind, PeerId peer, const std::string& text)
{
   if (g_events.size() >= kMaxEvents) {
      log_line("Net: Lua event queue full, dropping the oldest event");
      g_events.pop_front();
   }
   g_events.push_back({kind, peer, text});
}

bool send_raw(PeerId id, const std::vector<uint8_t>& bytes)
{
   return g_transport && g_transport->send(id, bytes.data(), bytes.size(), true);
}

void send_snapshot(PeerId id, Peer& p)
{
   const size_t total = g_host_snapshot.size();
   for (size_t off = 0; off < total; off += wire::kMaxSnapshotChunk) {
      const size_t n = total - off < wire::kMaxSnapshotChunk ? total - off : wire::kMaxSnapshotChunk;
      send_raw(id, wire::make_snapshot(++p.out_seq, g_session, g_host_snapshot_id, (uint32_t)total, (uint32_t)off,
                                       g_host_snapshot_checksum, g_host_snapshot.data() + off, n));
   }
}

void kick_peer(PeerId id, Peer& p, const char* why)
{
   p.kicked = true;
   g_transport->kick(id, why);
}

Peer* find_peer(PeerId id)
{
   auto it = g_peers.find(id);
   return it == g_peers.end() ? nullptr : &it->second;
}

void handle_message(PeerId id, Peer& p, const std::vector<uint8_t>& data)
{
   if (p.kicked) return;
   if (!p.msgs.take(1) || !p.bytes.take((double)data.size())) {
      log_line("Net: peer %llu is sending too fast, disconnecting it", (unsigned long long)id);
      kick_peer(id, p, "sent too many messages");
      return;
   }

   wire::Message m;
   const wire::Error err = wire::decode(data.data(), data.size(), m);
   if (err != wire::Error::None) {
      log_line("Net: dropped a %u-byte message from peer %llu: %s", (unsigned)data.size(),
               (unsigned long long)id, wire::error_name(err));
      if (++p.malformed >= kMaxMalformed) kick_peer(id, p, "sent too many malformed messages");
      return;
   }
   if (m.header.session != g_session) {
      log_line("Net: dropped %s from peer %llu: wrong session", wire::type_name(m.header.type),
               (unsigned long long)id);
      return;
   }
   if (m.header.seq <= p.in_seq) {
      log_line("Net: dropped %s from peer %llu: old or repeated (sequence %u, last %u)",
               wire::type_name(m.header.type), (unsigned long long)id, m.header.seq, p.in_seq);
      return;
   }
   p.in_seq = m.header.seq;

   const wire::Type type = (wire::Type)m.header.type;
   if (!p.hello_done && type != wire::Type::Hello) {
      log_line("Net: dropped %s from peer %llu: sent before Hello", wire::type_name(m.header.type),
               (unsigned long long)id);
      return;
   }

   switch (type) {
   case wire::Type::Hello:
      if (p.hello_done) return;
      if (m.hello_protocol != GCT_PROTOCOL_VERSION) {
         log_line("Net: peer %llu uses protocol %u (mod %s), this mod uses %u; disconnecting",
                  (unsigned long long)id, m.hello_protocol, m.hello_mod_version.c_str(), GCT_PROTOCOL_VERSION);
         kick_peer(id, p, "different protocol version");
         return;
      }
      p.hello_done = true;
      log_line("Net: peer %llu joined (mod %s)", (unsigned long long)id, m.hello_mod_version.c_str());
      push_event(NetEvent::Kind::Joined, id, m.hello_mod_version);
      // Measure the round trip once on join.
      send_raw(id, wire::make_ping(++p.out_seq, g_session, p.next_ping_id++, now_us()));
      // A player who joins mid-campaign gets the galaxy right away.
      if (g_transport->is_host() && !g_host_snapshot.empty()) send_snapshot(id, p);
      break;

   case wire::Type::Ping:
      send_raw(id, wire::make_pong(++p.out_seq, g_session, m.ping_id, m.ping_time_us));
      break;

   case wire::Type::Pong: {
      const uint64_t t = now_us();
      if (m.ping_time_us > t) return; // a time from the future is not ours
      log_line("Net: ping to peer %llu: %.2f ms round trip", (unsigned long long)id,
               (double)(t - m.ping_time_us) / 1000.0);
      break;
   }

   case wire::Type::TestSeq:
      if (m.test_n != p.test_expected && !p.test_out_of_order) {
         p.test_out_of_order = true;
         log_line("Net: test message %u from peer %llu arrived when %u was expected",
                  m.test_n, (unsigned long long)id, p.test_expected);
      }
      p.test_expected = m.test_n + 1;
      if (++p.test_count % 1000 == 0)
         log_line("Net: %u test messages from peer %llu, %s", p.test_count, (unsigned long long)id,
                  p.test_out_of_order ? "SOME OUT OF ORDER" : "all in order");
      break;

   case wire::Type::Text:
      push_event(NetEvent::Kind::Text, id, m.text);
      break;

   case wire::Type::Bye:
      log_line("Net: peer %llu is leaving", (unsigned long long)id);
      kick_peer(id, p, "left");
      break;

   case wire::Type::Control:
      if (g_control_handler)
         g_control_handler(id, std::vector<uint8_t>(m.control.begin(), m.control.end()));
      break;

   case wire::Type::Snapshot: {
      if (g_transport->is_host()) {
         log_line("Net: dropped Snapshot from peer %llu: only the host sends the galaxy", (unsigned long long)id);
         return;
      }
      if (m.snap_offset == 0) { // a new snapshot starts
         p.snap_id = m.snap_id;
         p.snap_total = m.snap_total;
         p.snap_checksum = m.snap_checksum;
         p.snap_buf.clear();
         p.snap_buf.reserve(m.snap_total);
      }
      // Chunks arrive in order on a reliable channel; anything else is a broken sender.
      if (m.snap_id != p.snap_id || m.snap_total != p.snap_total || m.snap_checksum != p.snap_checksum ||
          m.snap_offset != p.snap_buf.size()) {
         log_line("Net: dropped a snapshot chunk from peer %llu: out of place", (unsigned long long)id);
         p.snap_buf.clear();
         p.snap_total = 0;
         return;
      }
      p.snap_buf.insert(p.snap_buf.end(), m.snap_chunk.begin(), m.snap_chunk.end());
      if (p.snap_buf.size() < p.snap_total) return;

      const uint64_t sum = gc::checksum(p.snap_buf.data(), p.snap_buf.size());
      if (sum != p.snap_checksum) {
         log_line("Net: snapshot %u from peer %llu failed its checksum, dropped", p.snap_id, (unsigned long long)id);
      } else if (g_snapshot_handler) {
         g_snapshot_handler(id, p.snap_buf, sum);
      }
      p.snap_buf.clear();
      p.snap_total = 0;
      break;
   }
   }
}

} // namespace

void net_configure(const NetSettings& settings)
{
   g_settings = settings;
}

static bool make_transport()
{
   if (g_transport && g_transport->active()) return false;
   if (g_settings.backend == "local") {
      g_transport = std::make_unique<LocalTransport>(g_settings.local_port);
      return true;
   }
#ifdef _WIN32
   if (g_settings.backend == "steam") {
      if (!SteamTransport::available()) {
         log_line("Net: the Steam backend is not available (see the Steam: lines above)");
         return false;
      }
      g_transport = std::make_unique<SteamTransport>(g_settings.max_players);
      return true;
   }
#endif
   log_line("Net: unknown backend \"%s\"", g_settings.backend.c_str());
   return false;
}

bool net_host()
{
   if (g_transport && g_transport->active()) return g_transport->is_host();
   if (!make_transport()) return false;
   if (!g_transport->create_lobby()) {
      log_line("Net: could not host on the %s backend", g_transport->name());
      return false;
   }
   if (g_settings.backend == "local")
      log_line("Net: hosting on the local backend (127.0.0.1 port %u)", (unsigned)g_settings.local_port);
   else
      log_line("Net: hosting on the %s backend", g_transport->name());
   return true;
}

bool net_join(const std::string& address)
{
   if (!make_transport()) return false;
   if (!g_transport->join_lobby(address)) {
      log_line("Net: could not join \"%s\" on the %s backend", address.c_str(), g_transport->name());
      return false;
   }
   log_line("Net: joining \"%s\" on the %s backend", address.c_str(), g_transport->name());
   return true;
}

void net_leave()
{
   if (!g_transport) return;
   for (auto& [id, p] : g_peers) send_raw(id, wire::make_bye(++p.out_seq, g_session));
   g_transport->leave_lobby();
   g_peers.clear();
   log_line("Net: left");
}

bool net_active()
{
   return g_transport && g_transport->active();
}

bool net_is_host()
{
   return g_transport && g_transport->is_host();
}

void net_update()
{
   if (!g_transport) return;

   std::vector<TransportEvent> events;
   g_transport->poll(events);

   for (TransportEvent& e : events) {
      switch (e.kind) {
      case TransportEvent::Kind::Connected: {
         Peer& p = g_peers[e.peer];
         log_line("Net: peer %llu connected", (unsigned long long)e.peer);
         send_raw(e.peer, wire::make_hello(++p.out_seq, g_session, GCT_PROTOCOL_VERSION, GCT_VERSION));
         break;
      }
      case TransportEvent::Kind::Disconnected: {
         Peer* p = find_peer(e.peer);
         log_line("Net: peer %llu disconnected: %s", (unsigned long long)e.peer, e.reason.c_str());
         if (p && p->hello_done) push_event(NetEvent::Kind::Left, e.peer, e.reason);
         g_peers.erase(e.peer);
         break;
      }
      case TransportEvent::Kind::Message: {
         Peer* p = find_peer(e.peer);
         if (p) handle_message(e.peer, *p, e.data);
         break;
      }
      }
   }
}

bool net_send_text(PeerId id, const std::string& text)
{
   Peer* p = find_peer(id);
   if (!p || !p->hello_done || p->kicked) return false;
   if (text.size() > wire::kMaxText) return false;
   for (unsigned char c : text)
      if (c < 0x20 || c == 0x7F) return false; // the other side would reject it
   return send_raw(id, wire::make_text(++p->out_seq, g_session, text));
}

void net_set_host_snapshot(const std::vector<uint8_t>& bytes, uint64_t checksum)
{
   if (bytes.empty() || bytes.size() > wire::kMaxSnapshot) return;
   g_host_snapshot = bytes;
   g_host_snapshot_checksum = checksum;
   ++g_host_snapshot_id;
   if (!g_transport || !g_transport->is_host()) return;
   int sent = 0;
   for (auto& [id, p] : g_peers) {
      if (!p.hello_done || p.kicked) continue;
      send_snapshot(id, p);
      ++sent;
   }
   log_line("Net: sent galaxy snapshot %u (%u bytes) to %d player(s)", g_host_snapshot_id, (unsigned)bytes.size(), sent);
}

void net_set_snapshot_handler(SnapshotHandler handler)
{
   g_snapshot_handler = handler;
}

bool net_send_control(PeerId id, const std::vector<uint8_t>& value)
{
   Peer* p = find_peer(id);
   if (!p || !p->hello_done || p->kicked || value.empty() || value.size() > wire::kMaxControl) return false;
   return send_raw(id, wire::make_control(++p->out_seq, g_session, value));
}

int net_broadcast_control(const std::vector<uint8_t>& value)
{
   if (!g_transport || !g_transport->is_host()) return 0;
   int sent = 0;
   for (auto& [id, p] : g_peers)
      if (net_send_control(id, value)) ++sent;
   return sent;
}

void net_set_control_handler(ControlHandler handler)
{
   g_control_handler = handler;
}

PeerId net_self_id()
{
   return g_transport ? g_transport->self_id() : 0;
}

std::string net_display_name(PeerId peer)
{
   std::string raw = g_transport ? g_transport->peer_name(peer) : std::string();
   std::string out;
   for (unsigned char c : raw) {
      if (out.size() >= 20) break;
      out += (c >= 0x20 && c <= 0x7E) ? (char)c : '?';
   }
   while (!out.empty() && out.back() == ' ') out.pop_back();
   return out.empty() ? "Player" : out;
}

bool net_pop_event(NetEvent& out)
{
   if (g_events.empty()) return false;
   out = std::move(g_events.front());
   g_events.pop_front();
   return true;
}
