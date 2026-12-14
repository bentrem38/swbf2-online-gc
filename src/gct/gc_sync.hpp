#pragma once

// Galactic Conquest sync (Phase 5).
//
// 5a: whenever the host's game saves its GC state (ifs_freeform_main:SaveState
// calls ScriptCB_SaveMetagameState with all 26 values), the mod copies those
// values into a gc::Value, encodes them, and sends the snapshot to every
// player. Players check it and log it. Applying it on their screen is 5b.

#include "lua_bridge.hpp"

void gc_sync_init();

// Called from the ScriptCB_SaveMetagameState wrapper, before the game's own
// function runs, with the 26 values still on the Lua stack.
void gc_sync_on_save_metagame(lua_State* L);
