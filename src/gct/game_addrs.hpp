#pragma once

// Addresses in the Steam BattlefrontII.exe that the mod uses.
//
// All values are unrelocated: they assume the .exe sits at 0x400000, the way
// swbf2decomp and BF2GameExt list them. Windows loads the .exe elsewhere
// (gct.log shows the real base), so always go through game_ptr() below.
//
// game_ptr() turns one of these into a usable pointer.
//
// These are only valid for the exact .exe that exe_check.cpp recognizes. The
// mod turns itself off for any other .exe, so no pattern scan is needed; every
// hook is still checked against the bytes on disk before it is installed.
//
// Source key: D = swbf2decomp ("FUNCTION/GLOBAL: SWBF2 0x..." comments),
//             B = BF2GameExt PatcherDLL/src/core/game_addrs.hpp (namespace steam)

#include <cstdint>

namespace addr {

constexpr uintptr_t kUnrelocatedBase = 0x00400000;

// ---- Functions hooked with Detours ------------------------------------------

// LuaHelper::InitState(): opens the Lua state and standard libraries. Runs when
// the shell (menus, Galactic Conquest map) and each battle start their Lua
// environment. BF2GameExt hooks it too; the two hooks stack. (D LuaHelper.cpp, B init_state)
constexpr uintptr_t LuaHelper_InitState = 0x005A0CE0;

// GameState::Update(): called once per frame by the main loop in WinMain, in
// menus and in battle, always on the game's main thread. (D GameState.cpp, pcMain.cpp)
constexpr uintptr_t GameState_Update = 0x0053AE90;

// ---- ScriptCB tables ---------------------------------------------------------
// Arrays of {const char* name, lua_CFunction fn} that the game registers as Lua
// globals at startup. Swapping a pointer in a table wraps that Lua function
// without changing any game code. (D LuaCallbacks*.cpp)

constexpr uintptr_t sCallbacks = 0x007E69E0;          // 91 entries (D LuaCallbacks.cpp)
constexpr unsigned sCallbacksCount = 91;
constexpr uintptr_t sLoadSaveCallbacks = 0x007E7170;  // 64 entries (D LuaCallbacks_LoadSave.cpp)
constexpr unsigned sLoadSaveCallbacksCount = 64;
constexpr uintptr_t sNetCallbacks = 0x007E7A60;       // 135 entries (D LuaCallbacks_Net.cpp)
constexpr unsigned sNetCallbacksCount = 135;

// ---- Lua functions wrapped through those tables -----------------------------

constexpr uintptr_t ScriptCB_EnterMission = 0x0057F060;         // battle launch from the shell (D)
constexpr uintptr_t ScriptCB_GetLastBattleVictory = 0x0057FAF0; // Lua reads the battle result (D)
constexpr uintptr_t ScriptCB_SaveMetagameState = 0x0058A1A0;    // GC state saved (D)
constexpr uintptr_t ScriptCB_LoadMetagameState = 0x0058A1C0;    // GC state loaded (D)
constexpr uintptr_t ScriptCB_BeginLobby = 0x00591F30;           // host a multiplayer game (D)
constexpr uintptr_t ScriptCB_LaunchLobby = 0x00592860;          // host starts the match (D)
constexpr uintptr_t ScriptCB_BeginJoinSpecial = 0x00594E00;     // join a game by session ID (D)

// ---- Lua 5.0.2 API inside the .exe (all __cdecl, as BF2GameExt calls them) ---
// Numbers are float in this build (LUA_NUMBER), so pass IDs as strings.

constexpr uintptr_t lua_gettop = 0x0069BBA0;     // (D lapi.cpp, B)
constexpr uintptr_t lua_settop = 0x0069C400;     // (D, B)
constexpr uintptr_t lua_insert = 0x0069BC00;     // (D, B)
constexpr uintptr_t lua_gettable = 0x0069BB60;   // (D, B)
constexpr uintptr_t lua_settable = 0x0069C3D0;   // (D, B)
constexpr uintptr_t lua_pushlstring = 0x0069C000; // (D, B)
constexpr uintptr_t lua_pushcclosure = 0x0069BF30; // (D, B)
constexpr uintptr_t lua_tostring = 0x0069C5B0;   // returns no length on Steam (D, B)
constexpr uintptr_t lua_pushnil = 0x0069C040;    // (D, B)
constexpr uintptr_t lua_pushboolean = 0x0069BF10; // (D, B)
constexpr uintptr_t lua_type = 0x0069C680;       // (D, B)
constexpr uintptr_t lua_pcall = 0x0069BEB0;      // (D, B)
constexpr uintptr_t lua_next = 0x0069BE70;       // (D, B)
constexpr uintptr_t lua_tonumber = 0x0069C510;   // returns float (D, B)
constexpr uintptr_t lua_toboolean = 0x0069C4D0;  // (D, B)
constexpr uintptr_t lua_newtable = 0x0069BDB0;   // (D, B)
constexpr uintptr_t lua_rawset = 0x0069C1E0;     // (D, B)
constexpr uintptr_t lua_checkstack = 0x0069B8E0; // (D, B)
constexpr uintptr_t lua_pushnumber = 0x0069C060; // takes float (D, B)
constexpr uintptr_t lua_dobuffer = 0x0069B700;   // load + pcall, errors go to _ALERT (D lauxlib.cpp, B)

constexpr int LUA_GLOBALSINDEX = -10001;
constexpr int LUA_REGISTRYINDEX = -10000;
constexpr int LUA_TNIL = 0;
constexpr int LUA_TBOOLEAN = 1;
constexpr int LUA_TNUMBER = 3;
constexpr int LUA_TSTRING = 4;
constexpr int LUA_TTABLE = 5;
constexpr int LUA_TFUNCTION = 6;

// LuaHelper globals: the one lua_State the game uses, and whether it is open.
constexpr uintptr_t LuaHelper_mState = 0x01E579A0;       // lua_State* (D LuaHelper.cpp, B g_lua_state_ptr)
constexpr uintptr_t LuaHelper_mbInitialized = 0x01E5794B; // bool (D LuaHelper.cpp)

// ---- Globals read every frame (read only) -----------------------------------

constexpr uintptr_t GameState_mCurrentStateHash = 0x01E563B8; // unsigned int (D GameState.cpp)
constexpr uintptr_t GameLoop_mbMetagameRules = 0x01E56033;    // bool (D GameLoop.cpp)

constexpr unsigned kStateHashMission = 0x8FF60339; // "mission"
constexpr unsigned kStateHashShell = 0x11E1FC01;   // "shell"

} // namespace addr

// Where Windows actually loaded the .exe. Set once in hooks_install.
extern uintptr_t g_exe_base;

template <class T>
inline T game_ptr(uintptr_t unrelocated)
{
   return (T)(unrelocated - addr::kUnrelocatedBase + g_exe_base);
}
