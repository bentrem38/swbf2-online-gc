#pragma once

// Steam backend: a Steam lobby to find each other, Steam P2P packets
// (ISteamNetworking, reliable mode) to talk.
//
// It calls the game's own steam_api.dll through its exported "flat" functions
// (SteamAPI_ISteamMatchmaking_CreateLobby and so on), found at run time with
// GetProcAddress. Nothing from the Steamworks SDK is shipped or linked, and the
// interface versions are the ones the game itself uses.
//
// Everything is polled once per frame from the main thread. No Steam
// callbacks are registered, so nothing interferes with the game's own.
//
// Security:
//   - packets are read only on the mod's own P2P channel
//   - packets are accepted only from current lobby members the mod has
//     connected to (a client: only the lobby owner); anything else is dropped
//   - lobbies are friends-only for now; the lobby browser comes in Phase 7
//   - this Steam API cannot force relay-only traffic, so two players may
//     connect directly and could see each other's IP address, as they already
//     do in the game's own multiplayer battles

#include <map>
#include <set>

#include "transport.hpp"

class SteamTransport : public Transport {
public:
   explicit SteamTransport(int max_players);
   ~SteamTransport() override;

   const char* name() const override { return "steam"; }
   // Starts creating a friends-only lobby. Finishes a few frames later.
   bool create_lobby() override;
   // `address`: a lobby ID, or "friend" to join the first friend found
   // playing this game in a mod lobby.
   bool join_lobby(const std::string& address) override;
   void leave_lobby() override;
   bool send(PeerId peer, const uint8_t* data, size_t size, bool reliable) override;
   void kick(PeerId peer, const char* why) override;
   void poll(std::vector<TransportEvent>& out) override;
   bool is_host() const override { return state_ == State::Creating || state_ == State::Hosting; }
   bool active() const override { return state_ != State::Idle; }
   PeerId self_id() const override;
   std::string peer_name(PeerId peer) const override;

   // False if steam_api.dll or one of its functions could not be found.
   static bool available();

private:
   enum class State { Idle, Creating, Hosting, Joining, Joined };

   void sync_members(std::vector<TransportEvent>& out);
   void check_sessions(std::vector<TransportEvent>& out);
   void read_packets(std::vector<TransportEvent>& out);
   void drop_peer(PeerId peer, const std::string& reason, std::vector<TransportEvent>& out);
   void fail(const char* what);

   int max_players_;
   State state_ = State::Idle;
   uint64_t call_ = 0;  // pending SteamAPICall_t
   uint64_t lobby_ = 0;
   uint64_t self_ = 0;
   PeerId host_ = 0;    // client side: the lobby owner
   std::set<PeerId> peers_;
   std::set<PeerId> kicked_;
   uint64_t next_sync_us_ = 0;
   std::vector<TransportEvent> pending_;
   bool logged_stranger_ = false;
};
