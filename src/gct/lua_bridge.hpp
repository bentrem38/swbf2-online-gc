#pragma once

// Lets the game's Lua scripts call the mod, and runs the mod's own scripts.
//
// The mod's Lua functions are registered in every Lua environment the game
// opens (the shell, and each battle). Its scripts, gct\scripts\shell.lua and
// gct\scripts\mission.lua, run on the first frame after their environment
// opens, once the game's own scripts have loaded. No stock file is replaced.

struct lua_State;
using lua_CFunction = int(__cdecl*)(lua_State*);

// Remembers where the scripts are and reads gct.ini. Called from GCT_Init.
void lua_bridge_init(const char* gct_dir, const char* ini_path);

// Called from the InitState hook when the game opens a new Lua environment.
void lua_bridge_on_new_state(lua_State* L);

// Called every frame from the GameState::Update hook (main thread).
void lua_bridge_on_frame(unsigned state_hash, lua_State* L);
