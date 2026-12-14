// Engine hooks.
//
// Two kinds of hook, chosen to touch as little of the game as possible:
//
// 1. Native hooks (Detours) on two functions that run with no arguments:
//    LuaHelper::InitState and GameState::Update. Before patching, the first
//    bytes are compared with the .exe on disk; if anything already changed
//    them, that hook is skipped and logged.
//
// 2. Lua function wrappers. The game registers its ScriptCB_* functions from
//    tables of {name, function pointer}. Swapping a pointer in those tables
//    (before the game registers them) wraps a Lua function without changing
//    any game code, so it cannot collide with byte patches from other mods.
//    BF2GameExt, for example, patches bytes inside ScriptCB_SaveMetagameState,
//    which is why that function is never detoured here.
//
// Every hook is independent: one that fails its check is turned off alone.
//
// Phase 2 hooks only log. Later phases replace the log lines with real work.
// Anything that calls game code must run from these hooks (the game's main
// thread), never from DllMain or from the networking thread.

#include "hooks.hpp"

#include <windows.h>
#include <detours.h>
#include <cstring>

#include "exe_check.hpp"
#include "game_addrs.hpp"
#include "log.hpp"
#include "lua_bridge.hpp"
#include "gc_sync.hpp"
#include "../net/net.hpp"

uintptr_t g_exe_base = 0;
static uintptr_t g_image_end = 0;
static char g_break_hook[64] = {}; // [Debug] BreakHook in gct.ini
static bool g_net_host_on_start = false; // [Debug] NetHostOnStart in gct.ini
static char g_net_join_on_start[32] = {}; // [Debug] NetJoinOnStart in gct.ini

static bool in_image(const void* p, size_t len)
{
   uintptr_t a = (uintptr_t)p;
   return a >= g_exe_base && a + len >= a && a + len <= g_image_end;
}

static bool debug_break(const char* name)
{
   return g_break_hook[0] && _stricmp(g_break_hook, name) == 0;
}

// =============================================================================
// Native hooks
// =============================================================================

using InitState_t = void(__cdecl*)();
using Update_t = bool(__cdecl*)();

static InitState_t o_InitState = nullptr;
static Update_t o_Update = nullptr;

// InitState returns early when the Lua state is already open, so it is a new
// Lua environment only when mbInitialized goes from false to true.
static void __cdecl h_InitState()
{
   bool* initialized = game_ptr<bool*>(addr::LuaHelper_mbInitialized);
   const bool was_open = *initialized;
   o_InitState();
   if (!was_open && *initialized)
      lua_bridge_on_new_state(*game_ptr<lua_State**>(addr::LuaHelper_mState));
}

static const char* state_name(unsigned hash)
{
   if (hash == addr::kStateHashShell) return "shell (menus / Galactic Conquest map)";
   if (hash == addr::kStateHashMission) return "mission (battle)";
   if (hash == 0) return "none";
   return "unknown";
}

// Runs once per frame on the main thread, after the game's own update.
static void on_frame()
{
   static bool first = true;
   static unsigned last_state = 0xFFFFFFFF;
   static int last_metagame = -1;

   if (first) {
      first = false;
      log_line("Hook fired: GameState::Update (first frame, main thread %lu)", GetCurrentThreadId());
      log_line("BF2GameExt loaded now: %s", GetModuleHandleA("BF2GameExt.dll") ? "yes" : "no");
      if (g_net_host_on_start) {
         log_line("Debug: NetHostOnStart=1 in gct.ini, hosting now");
         net_host();
      } else if (g_net_join_on_start[0]) {
         log_line("Debug: NetJoinOnStart=%s in gct.ini, joining now", g_net_join_on_start);
         net_join(g_net_join_on_start);
      }
   }

   net_update();

   const unsigned state = *game_ptr<const unsigned*>(addr::GameState_mCurrentStateHash);
   if (state != last_state) {
      last_state = state;
      log_line("Game state: %s (0x%08X)", state_name(state), state);
   }

   const int metagame = *game_ptr<const bool*>(addr::GameLoop_mbMetagameRules) ? 1 : 0;
   if (metagame != last_metagame) {
      last_metagame = metagame;
      log_line("Galactic Conquest rules: %s", metagame ? "on" : "off");
   }

   lua_bridge_on_frame(state, *game_ptr<lua_State**>(addr::LuaHelper_mState));
}

static bool __cdecl h_Update()
{
   const bool keep_running = o_Update();
   on_frame();
   return keep_running;
}

struct NativeHook {
   const char* name;
   uintptr_t address;
   void** original;
   void* detour;
};

static void install_native(const NativeHook& h)
{
   // 16 bytes covers the 5-byte jump Detours writes plus the instructions it moves.
   constexpr size_t kCheckLen = 16;

   if (debug_break(h.name)) {
      log_line("Hook OFF: %s (Debug: BreakHook=%s in gct.ini)", h.name, g_break_hook);
      return;
   }
   if (!exe_code_matches_disk(g_exe_base, h.address, kCheckLen)) {
      log_line("Hook OFF: %s at 0x%08X: bytes differ from the .exe on disk "
               "(another mod changed them). This feature is disabled.",
               h.name, (unsigned)h.address);
      return;
   }

   *h.original = game_ptr<void*>(h.address);
   LONG err = DetourTransactionBegin();
   if (err == NO_ERROR) err = DetourUpdateThread(GetCurrentThread());
   if (err == NO_ERROR) err = DetourAttach(h.original, h.detour);
   if (err == NO_ERROR) {
      err = DetourTransactionCommit();
   } else {
      DetourTransactionAbort();
   }

   if (err == NO_ERROR) {
      log_line("Hook on:  %s at 0x%08X", h.name, (unsigned)(uintptr_t)game_ptr<void*>(h.address));
   } else {
      *h.original = nullptr;
      log_line("Hook OFF: %s: Detours error %ld. This feature is disabled.", h.name, err);
   }
}

// =============================================================================
// Lua function wrappers
// =============================================================================

struct LuaHook {
   const char* name;
   uintptr_t address;   // where the table entry should point (unrelocated)
   const char* event;   // what it means, for the log
   lua_CFunction wrapper;
   lua_CFunction original;
   void (*before)(lua_State*); // runs before the game's function, if set
};

static int call_lua_hook(int index, lua_State* L);

template <int I>
static int __cdecl lua_wrapper(lua_State* L)
{
   return call_lua_hook(I, L);
}

static LuaHook g_lua_hooks[] = {
   {"ScriptCB_EnterMission", addr::ScriptCB_EnterMission, "battle launch", lua_wrapper<0>, nullptr, nullptr},
   {"ScriptCB_GetLastBattleVictory", addr::ScriptCB_GetLastBattleVictory, "battle result read", lua_wrapper<1>, nullptr, nullptr},
   {"ScriptCB_SaveMetagameState", addr::ScriptCB_SaveMetagameState, "Galactic Conquest save", lua_wrapper<2>, nullptr, gc_sync_on_save_metagame},
   {"ScriptCB_LoadMetagameState", addr::ScriptCB_LoadMetagameState, "Galactic Conquest load", lua_wrapper<3>, nullptr, nullptr},
   {"ScriptCB_BeginLobby", addr::ScriptCB_BeginLobby, "host multiplayer game", lua_wrapper<4>, nullptr, nullptr},
   {"ScriptCB_LaunchLobby", addr::ScriptCB_LaunchLobby, "host starts match", lua_wrapper<5>, nullptr, nullptr},
   {"ScriptCB_BeginJoinSpecial", addr::ScriptCB_BeginJoinSpecial, "join game by ID", lua_wrapper<6>, nullptr, nullptr},
};

static int call_lua_hook(int index, lua_State* L)
{
   LuaHook& h = g_lua_hooks[index];
   log_line("Hook fired: %s (%s)", h.name, h.event);
   if (h.before) h.before(L);
   return h.original(L);
}

struct CallbackEntry {
   const char* name;
   lua_CFunction fn;
};

struct CallbackTable {
   const char* label;
   uintptr_t address;
   unsigned count;
};

static const CallbackTable kTables[] = {
   {"sCallbacks", addr::sCallbacks, addr::sCallbacksCount},
   {"sLoadSaveCallbacks", addr::sLoadSaveCallbacks, addr::sLoadSaveCallbacksCount},
   {"sNetCallbacks", addr::sNetCallbacks, addr::sNetCallbacksCount},
};

// Finds the single table entry for this hook. Returns null if the name is
// missing, appears more than once, or points somewhere unexpected.
static CallbackEntry* find_entry(const LuaHook& h, const char** why)
{
   const size_t name_len = strlen(h.name) + 1;
   const lua_CFunction expected = game_ptr<lua_CFunction>(h.address);
   CallbackEntry* found = nullptr;
   int matches = 0;

   for (const CallbackTable& t : kTables) {
      auto entries = game_ptr<CallbackEntry*>(t.address);
      if (!in_image(entries, sizeof(CallbackEntry) * t.count)) {
         *why = "table outside the .exe";
         return nullptr;
      }
      for (unsigned i = 0; i < t.count; i++) {
         const char* name = entries[i].name;
         if (!in_image(name, name_len) || memcmp(name, h.name, name_len) != 0) continue;
         ++matches;
         found = &entries[i];
      }
   }

   if (matches == 0) {
      *why = "name not found in the ScriptCB tables";
      return nullptr;
   }
   if (matches > 1) {
      *why = "name found more than once";
      return nullptr;
   }
   if (found->fn != expected) {
      *why = "entry points to a different function (another mod changed it)";
      return nullptr;
   }
   return found;
}

static void install_lua(LuaHook& h)
{
   if (debug_break(h.name)) {
      log_line("Hook OFF: %s (Debug: BreakHook=%s in gct.ini)", h.name, g_break_hook);
      return;
   }

   const char* why = "";
   CallbackEntry* entry = find_entry(h, &why);
   if (!entry) {
      log_line("Hook OFF: %s: %s. This feature is disabled.", h.name, why);
      return;
   }

   DWORD old_protect = 0;
   if (!VirtualProtect(&entry->fn, sizeof(entry->fn), PAGE_READWRITE, &old_protect)) {
      log_line("Hook OFF: %s: could not make its table entry writable.", h.name);
      return;
   }
   h.original = entry->fn;
   entry->fn = h.wrapper;
   VirtualProtect(&entry->fn, sizeof(entry->fn), old_protect, &old_protect);

   log_line("Hook on:  %s (Lua wrapper)", h.name);
}

// =============================================================================

void hooks_install(uintptr_t exe_base, const char* ini_path)
{
   g_exe_base = exe_base;
   auto dos = (const IMAGE_DOS_HEADER*)exe_base;
   auto nt = (const IMAGE_NT_HEADERS32*)(exe_base + dos->e_lfanew);
   g_image_end = exe_base + nt->OptionalHeader.SizeOfImage;

   GetPrivateProfileStringA("Debug", "BreakHook", "", g_break_hook, sizeof(g_break_hook), ini_path);
   g_net_host_on_start = GetPrivateProfileIntA("Debug", "NetHostOnStart", 0, ini_path) != 0;
   GetPrivateProfileStringA("Debug", "NetJoinOnStart", "", g_net_join_on_start, sizeof(g_net_join_on_start),
                            ini_path);

   const NativeHook native[] = {
      {"LuaHelper::InitState", addr::LuaHelper_InitState, (void**)&o_InitState, (void*)h_InitState},
      {"GameState::Update", addr::GameState_Update, (void**)&o_Update, (void*)h_Update},
   };
   for (const NativeHook& h : native) install_native(h);
   for (LuaHook& h : g_lua_hooks) install_lua(h);
}
