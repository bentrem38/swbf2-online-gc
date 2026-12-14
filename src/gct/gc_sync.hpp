#pragma once

// Galactic Conquest sync (Phase 5).
//
// 5a: whenever the host's game saves its GC state (ifs_freeform_main:SaveState
// calls ScriptCB_SaveMetagameState with all 26 values), the mod copies those
// values into a gc::Value, encodes them, and sends the snapshot to every
// player. Players check it and log it.
//
// 5b: a player hands the snapshot to Lua (gct_apply_galaxy in shell.lua),
// which stores it with the game's own ScriptCB_SaveMetagameState and restarts
// the shell. The game then opens Galactic Conquest from that state exactly as
// it does after loading a save, so the game's own code draws the galaxy.

#include "lua_bridge.hpp"

void gc_sync_init();

// Called from the ScriptCB_SaveMetagameState wrapper, before the game's own
// function runs, with the 26 values still on the Lua stack.
void gc_sync_on_save_metagame(lua_State* L);

// 5b: a player applies the host's galaxy once they are in the shell. Called
// every frame from the frame hook when the Lua environment is ready.
void gc_sync_on_frame(unsigned state_hash, lua_State* L);

// 5c: registers the Lua functions for turns and actions in a new Lua
// environment: GCT_GcSend, GCT_KeepSet, GCT_KeepGet, GCT_NetSelf, GCT_NetName.
// Control messages reach Lua as gct_on_gc_message(from, msg) in the shell.
void gc_sync_register(lua_State* L);
