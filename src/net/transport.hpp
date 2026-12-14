#pragma once

// One interface for every way the mod can reach other players. The rest of
// the mod only talks to this, so the local backend (development) and the
// Steam backend (players) are interchangeable, and a GOG Galaxy backend can
// be added later the same way.
//
// Topology is a star: the host connects to every player, players connect
// only to the host. That matches the host-authoritative design.
//
// A transport moves whole messages (see wire.hpp). It does not read them,
// except for the local backend's framing, which uses wire::frame_size.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Identifies a connection. Steam IDs on Steam, small numbers locally. Never
// taken from message contents.
using PeerId = uint64_t;

struct TransportEvent {
   enum class Kind { Connected, Disconnected, Message };
   Kind kind = Kind::Message;
   PeerId peer = 0;
   std::vector<uint8_t> data; // Message: one whole message
   std::string reason;        // Disconnected: why
};

class Transport {
public:
   virtual ~Transport() = default;
   virtual const char* name() const = 0;

   // Host a lobby others can join.
   virtual bool create_lobby() = 0;
   // Join a lobby. `address` is backend-specific (local: "port", Steam: lobby ID).
   virtual bool join_lobby(const std::string& address) = 0;
   // Disconnect from everyone and stop hosting.
   virtual void leave_lobby() = 0;

   virtual bool send(PeerId peer, const uint8_t* data, size_t size, bool reliable) = 0;
   // Drops one peer, for example after a broken message.
   virtual void kick(PeerId peer, const char* why) = 0;
   // Collects everything that happened since the last call. Never blocks.
   virtual void poll(std::vector<TransportEvent>& out) = 0;

   virtual bool is_host() const = 0;
   virtual bool active() const = 0;

   // This player's own ID, comparable with peer IDs on other machines.
   virtual PeerId self_id() const { return 0; }
   // A display name for a peer, or for yourself with self_id(). Not cleaned
   // up: callers must sanitize it before showing it.
   virtual std::string peer_name(PeerId peer) const { return "Player " + std::to_string(peer); }
};
