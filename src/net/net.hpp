#pragma once

// The mod's networking session: one transport, the players connected to it,
// the handshake, message checks, rate limits, and events for Lua.
//
// Main thread only. net_update() runs once per frame from the
// GameState::Update hook; there is no networking thread.

#include <cstdint>
#include <string>
#include <vector>

#include "transport.hpp"

struct NetSettings {
   std::string backend = "steam"; // "steam" for players, "local" for development
   uint16_t local_port = 47100;
   int max_players = 4;           // the host included
};

struct NetEvent {
   enum class Kind { Joined, Left, Text };
   Kind kind = Kind::Text;
   PeerId peer = 0;
   std::string text; // Joined: the peer's mod version; Left: the reason; Text: the text
};

void net_configure(const NetSettings& settings);

bool net_host();
bool net_join(const std::string& address);
void net_leave();
bool net_active();
bool net_is_host();

// Main thread, once per frame.
void net_update();

bool net_send_text(PeerId peer, const std::string& text);

// Next event for Lua, oldest first. False when there are none.
bool net_pop_event(NetEvent& out);

// ---- Galaxy snapshots (Phase 5) ------------------------------------------------
// The host's whole Galactic Conquest state, as bytes (see gc/value.hpp).

// Host: remember this snapshot and send it to every player now, and to each
// player who joins later.
void net_set_host_snapshot(const std::vector<uint8_t>& bytes, uint64_t checksum);

// Player: called once a whole snapshot from the host has arrived and its
// checksum matches. The bytes still have to be decoded and checked.
using SnapshotHandler = void (*)(PeerId host, const std::vector<uint8_t>& bytes, uint64_t checksum);
void net_set_snapshot_handler(SnapshotHandler handler);

// ---- Control messages (Phase 5c) ------------------------------------------------
// Small encoded gc::Values: turn state from the host, action requests from
// players. Players only accept them from the host; the host only from joined
// players. Contents are checked by the receiver (gc_sync and Lua).

bool net_send_control(PeerId peer, const std::vector<uint8_t>& value);
int net_broadcast_control(const std::vector<uint8_t>& value); // host: to every joined player
using ControlHandler = void (*)(PeerId from, const std::vector<uint8_t>& value);
void net_set_control_handler(ControlHandler handler);

// This player's ID, and a display name (made safe to show: printable ASCII,
// at most 20 characters).
PeerId net_self_id();
std::string net_display_name(PeerId peer);
