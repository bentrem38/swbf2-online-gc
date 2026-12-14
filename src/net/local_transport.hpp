#pragma once

// Development backend: TCP on 127.0.0.1 only, so it is never reachable from
// another computer. TCP gives reliable, in-order delivery, which is what the
// Steam backend provides too.

#include <map>
#include <memory>

#include "transport.hpp"

class LocalTransport : public Transport {
public:
   explicit LocalTransport(uint16_t port);
   ~LocalTransport() override;

   const char* name() const override { return "local"; }
   bool create_lobby() override;
   bool join_lobby(const std::string& address) override;
   void leave_lobby() override;
   bool send(PeerId peer, const uint8_t* data, size_t size, bool reliable) override;
   void kick(PeerId peer, const char* why) override;
   void poll(std::vector<TransportEvent>& out) override;
   bool is_host() const override { return listen_sock_ != kNoSocket; }
   bool active() const override { return listen_sock_ != kNoSocket || !conns_.empty(); }

private:
   using Socket = uintptr_t;
   static constexpr Socket kNoSocket = ~(Socket)0;

   struct Conn {
      Socket sock = kNoSocket;
      std::vector<uint8_t> in;
      std::vector<uint8_t> out;
      bool closing = false;
      std::string close_reason;
   };

   void close_conn(PeerId peer, const std::string& reason, std::vector<TransportEvent>& out);
   bool flush(Conn& c);

   uint16_t port_;
   Socket listen_sock_ = kNoSocket;
   std::map<PeerId, Conn> conns_;
   PeerId next_peer_ = 1;
   std::vector<TransportEvent> pending_; // events raised outside poll()
};
