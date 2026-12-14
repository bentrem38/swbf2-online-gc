#include "local_transport.hpp"

#include <cstdlib>
#include <cstring>

#include "wire.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen_t = int;
static int last_error() { return WSAGetLastError(); }
static bool would_block(int e) { return e == WSAEWOULDBLOCK; }
static void close_socket(uintptr_t s) { closesocket((SOCKET)s); }
static bool set_nonblocking(uintptr_t s)
{
   u_long on = 1;
   return ioctlsocket((SOCKET)s, FIONBIO, &on) == 0;
}
static bool net_startup()
{
   static bool started = false;
   if (!started) {
      WSADATA wsa;
      started = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
   }
   return started;
}
static const int kSendFlags = 0;
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
static int last_error() { return errno; }
static bool would_block(int e) { return e == EWOULDBLOCK || e == EAGAIN; }
static void close_socket(uintptr_t s) { close((int)s); }
static bool set_nonblocking(uintptr_t s) { return fcntl((int)s, F_SETFL, O_NONBLOCK) == 0; }
static bool net_startup() { return true; }
static const int kSendFlags = MSG_NOSIGNAL;
#endif

using Sock = decltype(socket(0, 0, 0)); // SOCKET on Windows, int elsewhere

static constexpr size_t kMaxOutBuffer = 16 * 1024 * 1024;

static sockaddr_in loopback(uint16_t port)
{
   sockaddr_in a{};
   a.sin_family = AF_INET;
   a.sin_port = htons(port);
   a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // 127.0.0.1 only
   return a;
}

static void set_nodelay(uintptr_t s)
{
   int on = 1;
   setsockopt((Sock)s, IPPROTO_TCP, TCP_NODELAY, (const char*)&on, sizeof(on));
}

LocalTransport::LocalTransport(uint16_t port) : port_(port) {}

LocalTransport::~LocalTransport()
{
   leave_lobby();
}

bool LocalTransport::create_lobby()
{
   if (active() || !net_startup()) return false;

   auto s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
   if ((uintptr_t)s == kNoSocket) return false;
   int on = 1;
#ifdef _WIN32
   // Stops any other program from taking over the port while we use it.
   setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&on, sizeof(on));
#else
   setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&on, sizeof(on));
#endif
   sockaddr_in a = loopback(port_);
   if (bind(s, (sockaddr*)&a, sizeof(a)) != 0 || listen(s, 8) != 0 || !set_nonblocking((uintptr_t)s)) {
      close_socket((uintptr_t)s);
      return false;
   }
   listen_sock_ = (Socket)s;
   return true;
}

bool LocalTransport::join_lobby(const std::string& address)
{
   if (active() || !net_startup()) return false;

   // The address is just a port number; the host is always 127.0.0.1.
   char* end = nullptr;
   const long port = strtol(address.c_str(), &end, 10);
   if (address.empty() || *end != '\0' || port <= 0 || port > 65535) return false;

   auto s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
   if ((uintptr_t)s == kNoSocket) return false;
   sockaddr_in a = loopback((uint16_t)port);
   if (connect(s, (sockaddr*)&a, sizeof(a)) != 0 || !set_nonblocking((uintptr_t)s)) {
      close_socket((uintptr_t)s);
      return false;
   }
   set_nodelay((uintptr_t)s);

   const PeerId host = next_peer_++;
   conns_[host].sock = (Socket)s;
   TransportEvent e;
   e.kind = TransportEvent::Kind::Connected;
   e.peer = host;
   pending_.push_back(std::move(e));
   return true;
}

void LocalTransport::leave_lobby()
{
   for (auto& [peer, c] : conns_) {
      flush(c);
      close_socket(c.sock);
   }
   conns_.clear();
   if (listen_sock_ != kNoSocket) {
      close_socket(listen_sock_);
      listen_sock_ = kNoSocket;
   }
   pending_.clear();
}

bool LocalTransport::send(PeerId peer, const uint8_t* data, size_t size, bool)
{
   auto it = conns_.find(peer);
   if (it == conns_.end() || it->second.closing) return false;
   Conn& c = it->second;
   if (c.out.size() + size > kMaxOutBuffer) {
      kick(peer, "not reading its messages (send buffer full)");
      return false;
   }
   c.out.insert(c.out.end(), data, data + size);
   flush(c);
   return true;
}

void LocalTransport::kick(PeerId peer, const char* why)
{
   auto it = conns_.find(peer);
   if (it == conns_.end() || it->second.closing) return;
   it->second.closing = true;
   it->second.close_reason = why;
}

bool LocalTransport::flush(Conn& c)
{
   size_t sent_total = 0;
   while (sent_total < c.out.size()) {
      const size_t chunk = c.out.size() - sent_total;
      const int n = ::send((Sock)c.sock, (const char*)c.out.data() + sent_total,
                           (int)(chunk > 1 << 20 ? 1 << 20 : chunk), kSendFlags);
      if (n > 0) {
         sent_total += (size_t)n;
         continue;
      }
      if (n < 0 && would_block(last_error())) break;
      c.out.erase(c.out.begin(), c.out.begin() + sent_total);
      return false; // connection broken
   }
   c.out.erase(c.out.begin(), c.out.begin() + sent_total);
   return true;
}

void LocalTransport::close_conn(PeerId peer, const std::string& reason, std::vector<TransportEvent>& out)
{
   auto it = conns_.find(peer);
   if (it == conns_.end()) return;
   close_socket(it->second.sock);
   conns_.erase(it);
   TransportEvent e;
   e.kind = TransportEvent::Kind::Disconnected;
   e.peer = peer;
   e.reason = reason;
   out.push_back(std::move(e));
}

void LocalTransport::poll(std::vector<TransportEvent>& out)
{
   for (auto& e : pending_) out.push_back(std::move(e));
   pending_.clear();

   // New connections.
   if (listen_sock_ != kNoSocket) {
      for (;;) {
         auto s = accept((Sock)listen_sock_, nullptr, nullptr);
         if ((uintptr_t)s == kNoSocket) break;
         if (!set_nonblocking((uintptr_t)s)) {
            close_socket((uintptr_t)s);
            continue;
         }
         set_nodelay((uintptr_t)s);
         const PeerId peer = next_peer_++;
         conns_[peer].sock = (Socket)s;
         TransportEvent e;
         e.kind = TransportEvent::Kind::Connected;
         e.peer = peer;
         out.push_back(std::move(e));
      }
   }

   std::vector<PeerId> to_close;
   std::vector<std::string> reasons;

   for (auto& [peer, c] : conns_) {
      if (c.closing) {
         flush(c);
         to_close.push_back(peer);
         reasons.push_back(c.close_reason);
         continue;
      }
      if (!flush(c)) {
         to_close.push_back(peer);
         reasons.push_back("connection lost");
         continue;
      }

      // Read everything available.
      bool closed = false;
      std::string why;
      uint8_t buf[64 * 1024];
      for (;;) {
         const int n = recv((Sock)c.sock, (char*)buf, sizeof(buf), 0);
         if (n > 0) {
            c.in.insert(c.in.end(), buf, buf + n);
            if (c.in.size() > 4 * wire::kMaxMessage) break; // read the rest next frame
            continue;
         }
         if (n == 0) {
            closed = true;
            why = "closed the connection";
         } else if (!would_block(last_error())) {
            closed = true;
            why = "connection lost";
         }
         break;
      }

      // Split the byte stream into whole messages. A broken header means the
      // stream can no longer be followed, so the connection is dropped.
      size_t pos = 0;
      while (c.in.size() - pos >= wire::kHeaderSize) {
         wire::Error err;
         const size_t total = wire::frame_size(c.in.data() + pos, c.in.size() - pos, err);
         if (err != wire::Error::None) {
            closed = true;
            why = std::string("sent a malformed message (") + wire::error_name(err) + "), dropped";
            break;
         }
         if (c.in.size() - pos < total) break;
         TransportEvent e;
         e.kind = TransportEvent::Kind::Message;
         e.peer = peer;
         e.data.assign(c.in.begin() + pos, c.in.begin() + pos + total);
         out.push_back(std::move(e));
         pos += total;
      }
      c.in.erase(c.in.begin(), c.in.begin() + pos);

      if (closed) {
         to_close.push_back(peer);
         reasons.push_back(why);
      }
   }

   for (size_t i = 0; i < to_close.size(); i++) close_conn(to_close[i], reasons[i], out);
}
