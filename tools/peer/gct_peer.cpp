// gct_peer: a stand-in second player for testing the local network backend.
//
// Start the game with [Debug] NetHostOnStart=1 in gct\gct.ini, wait for the
// main menu, then run:
//
//     build\Release\gct_peer.exe            (port 47100)
//     build\Release\gct_peer.exe 47200      (another port)
//
// It uses the mod's own message code (src/net) and runs every Phase 4 local
// test against the game, printing PASS or FAIL for each:
//   1. handshake       Hello both ways, answers the game's ping
//   2. ping            5 round trips, times printed
//   3. order           10,000 numbered messages (the game logs whether they
//                      arrived complete and in order)
//   4. malformed       bad messages the game must drop without disconnecting,
//                      then a normal message to show the connection still works
//   5. garbage         raw garbage; the game must close the connection
//   6. reconnect       joins again, text round trip through Lua, then leaves

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../../src/gct/version.hpp"
#include "../../src/net/local_transport.hpp"
#include "../../src/net/wire.hpp"

using namespace std::chrono;

static uint64_t now_us()
{
   return (uint64_t)duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

struct Peer {
   LocalTransport t;
   PeerId host = 0;
   bool connected = false;
   bool host_hello = false;
   uint32_t seq = 0;
   std::vector<std::string> texts;
   std::vector<double> rtts;

   explicit Peer(uint16_t port) : t(port) {}

   void send_bytes(const std::vector<uint8_t>& b) { t.send(host, b.data(), b.size(), true); }

   // Handles everything that arrived. Returns false once disconnected.
   bool pump()
   {
      std::vector<TransportEvent> ev;
      t.poll(ev);
      for (auto& e : ev) {
         if (e.kind == TransportEvent::Kind::Connected) {
            host = e.peer;
            connected = true;
            send_bytes(wire::make_hello(++seq, 0, GCT_PROTOCOL_VERSION, std::string("gct_peer ") + GCT_VERSION));
         } else if (e.kind == TransportEvent::Kind::Disconnected) {
            connected = false;
         } else {
            wire::Message m;
            if (wire::decode(e.data.data(), e.data.size(), m) != wire::Error::None) {
               printf("  ! the game sent a message this tool cannot decode\n");
               continue;
            }
            switch ((wire::Type)m.header.type) {
            case wire::Type::Hello: host_hello = true; break;
            case wire::Type::Ping: send_bytes(wire::make_pong(++seq, 0, m.ping_id, m.ping_time_us)); break;
            case wire::Type::Pong: rtts.push_back((double)(now_us() - m.ping_time_us) / 1000.0); break;
            case wire::Type::Text: texts.push_back(m.text); break;
            default: break;
            }
         }
      }
      return connected;
   }

   template <class Done>
   bool wait(Done done, int ms)
   {
      const auto end = steady_clock::now() + milliseconds(ms);
      while (steady_clock::now() < end) {
         pump();
         if (done()) return true;
         std::this_thread::sleep_for(milliseconds(2));
      }
      return false;
   }
};

static int g_failures = 0;
static void result(const char* step, bool ok, const char* detail = "")
{
   printf("%s  %s %s\n", ok ? "PASS" : "FAIL", step, detail);
   if (!ok) g_failures++;
}

static std::vector<uint8_t> raw_header(uint8_t version, uint8_t type, uint16_t len, uint32_t seq)
{
   return {version, type, (uint8_t)len, (uint8_t)(len >> 8), (uint8_t)seq, (uint8_t)(seq >> 8),
           (uint8_t)(seq >> 16), (uint8_t)(seq >> 24), 0, 0, 0, 0};
}

static bool connect_and_hello(Peer& p, const std::string& port)
{
   if (!p.t.join_lobby(port)) return false;
   return p.wait([&] { return p.connected && p.host_hello; }, 5000);
}

static bool text_round_trip(Peer& p, const std::string& text)
{
   const size_t before = p.texts.size();
   p.send_bytes(wire::make_text(++p.seq, 0, text));
   return p.wait([&] { return p.texts.size() > before; }, 3000) &&
          p.texts.back().find(text) != std::string::npos;
}

int main(int argc, char** argv)
{
   const std::string port = argc > 1 ? argv[1] : "47100";
   printf("gct_peer %s (protocol %d), connecting to 127.0.0.1:%s\n\n", GCT_VERSION, GCT_PROTOCOL_VERSION,
          port.c_str());

   {
      Peer p((uint16_t)atoi(port.c_str()));

      // 1. Handshake.
      const bool hello = connect_and_hello(p, port);
      result("1 handshake", hello, hello ? "" : "(is the game at the main menu with NetHostOnStart=1?)");
      if (!hello) return 1;

      // 2. Ping.
      for (uint32_t i = 1; i <= 5; i++) {
         p.send_bytes(wire::make_ping(++p.seq, 0, i, now_us()));
         p.wait([&] { return p.rtts.size() >= i; }, 2000);
      }
      char detail[128] = "";
      if (!p.rtts.empty())
         snprintf(detail, sizeof(detail), "(round trips: %.2f %.2f %.2f %.2f %.2f ms)", p.rtts[0],
                  p.rtts.size() > 1 ? p.rtts[1] : 0, p.rtts.size() > 2 ? p.rtts[2] : 0,
                  p.rtts.size() > 3 ? p.rtts[3] : 0, p.rtts.size() > 4 ? p.rtts[4] : 0);
      result("2 ping", p.rtts.size() == 5, detail);

      // 3. Order: 10,000 numbered messages in one burst.
      for (uint32_t n = 1; n <= 10000; n++) p.send_bytes(wire::make_test_seq(++p.seq, 0, n));
      p.wait([] { return false; }, 500); // let the game drain them
      result("3 order", p.connected, "(sent 10000; check gct.log for \"10000 test messages ... all in order\")");

      // 4. Malformed messages the game must drop and survive.
      {
         // Unknown type.
         p.send_bytes(raw_header(GCT_PROTOCOL_VERSION, 99, 0, ++p.seq));
         // Text whose string claims 500 bytes but carries 8.
         auto b = raw_header(GCT_PROTOCOL_VERSION, (uint8_t)wire::Type::Text, 10, ++p.seq);
         const uint8_t bad_text[10] = {0xF4, 0x01, 'h', 'e', 'l', 'l', 'o', '!', '!', '!'};
         b.insert(b.end(), bad_text, bad_text + 10);
         p.send_bytes(b);
         // Ping with 4 extra bytes.
         auto ping = wire::make_ping(++p.seq, 0, 77, now_us());
         ping[2] = (uint8_t)(ping[2] + 4);
         ping.insert(ping.end(), {1, 2, 3, 4});
         p.send_bytes(ping);
         // Text with a control character.
         p.send_bytes(wire::make_text(++p.seq, 0, std::string("bell \x07 character")));
         // A replay: a sequence number the game already saw.
         p.send_bytes(wire::make_test_seq(5, 0, 5));
      }
      const bool alive = text_round_trip(p, "still connected after bad messages");
      result("4 malformed", alive, alive ? "(5 bad messages dropped; check gct.log for the 5 \"dropped\" lines)"
                                         : "(no echo: the game dropped the connection or Lua did not answer)");

      // 5. Garbage: the stream can no longer be followed, so the game must disconnect.
      const std::vector<uint8_t> garbage(16, 0xDE);
      p.send_bytes(garbage);
      const bool dropped = p.wait([&] { return !p.connected; }, 5000);
      result("5 garbage", dropped, dropped ? "(the game closed the connection)" : "(still connected)");
   }

   {
      // 6. Reconnect, talk through Lua, leave politely.
      Peer p((uint16_t)atoi(port.c_str()));
      bool ok = connect_and_hello(p, port) && text_round_trip(p, "hello again");
      p.send_bytes(wire::make_bye(++p.seq, 0));
      p.wait([] { return false; }, 300);
      result("6 reconnect", ok, ok ? "(Lua echoed the text; check gct.log for \"left\")" : "");
   }

   printf("\n%s\n", g_failures ? "Some tests FAILED." : "All tests passed.");
   return g_failures ? 1 : 0;
}
