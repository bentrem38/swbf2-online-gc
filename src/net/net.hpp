#pragma once

// The mod's networking session: one transport, the players connected to it,
// the handshake, message checks, rate limits, and events for Lua.
//
// Main thread only. net_update() runs once per frame from the
// GameState::Update hook; there is no networking thread.

#include <cstdint>
#include <string>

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
