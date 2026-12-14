#include "lua_bridge.hpp"

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>

#include <cstdlib>
#include <string>

#include "../net/net.hpp"
#include "game_addrs.hpp"
#include "log.hpp"
#include "version.hpp"

// ---- The game's own Lua functions --------------------------------------------
// The mod never brings its own copy of Lua: two copies would not share state.

namespace lua {
using gettop_t = int(__cdecl*)(lua_State*);
using settop_t = void(__cdecl*)(lua_State*, int);
using insert_t = void(__cdecl*)(lua_State*, int);
using gettable_t = void(__cdecl*)(lua_State*, int);
using settable_t = void(__cdecl*)(lua_State*, int);
using pushlstring_t = void(__cdecl*)(lua_State*, const char*, size_t);
using pushcclosure_t = void(__cdecl*)(lua_State*, lua_CFunction, int);
using tostring_t = const char*(__cdecl*)(lua_State*, int);
using dobuffer_t = int(__cdecl*)(lua_State*, const char*, size_t, const char*);
using pushnil_t = void(__cdecl*)(lua_State*);
using pushboolean_t = void(__cdecl*)(lua_State*, int);
using type_t = int(__cdecl*)(lua_State*, int);
using pcall_t = int(__cdecl*)(lua_State*, int, int, int);

static gettop_t gettop;
static settop_t settop;
static insert_t insert;
static gettable_t gettable;
static settable_t settable;
static pushlstring_t pushlstring;
static pushcclosure_t pushcclosure;
static tostring_t tostring;
static dobuffer_t dobuffer;
static pushnil_t pushnil;
static pushboolean_t pushboolean;
static type_t type;
static pcall_t pcall;

static void resolve()
{
   gettop = game_ptr<gettop_t>(addr::lua_gettop);
   settop = game_ptr<settop_t>(addr::lua_settop);
   insert = game_ptr<insert_t>(addr::lua_insert);
   gettable = game_ptr<gettable_t>(addr::lua_gettable);
   settable = game_ptr<settable_t>(addr::lua_settable);
   pushlstring = game_ptr<pushlstring_t>(addr::lua_pushlstring);
   pushcclosure = game_ptr<pushcclosure_t>(addr::lua_pushcclosure);
   tostring = game_ptr<tostring_t>(addr::lua_tostring);
   dobuffer = game_ptr<dobuffer_t>(addr::lua_dobuffer);
   pushnil = game_ptr<pushnil_t>(addr::lua_pushnil);
   pushboolean = game_ptr<pushboolean_t>(addr::lua_pushboolean);
   type = game_ptr<type_t>(addr::lua_type);
   pcall = game_ptr<pcall_t>(addr::lua_pcall);
}

static void pushstring(lua_State* L, const char* s)
{
   pushlstring(L, s, strlen(s));
}

static void set_global_function(lua_State* L, const char* name, lua_CFunction fn)
{
   pushstring(L, name);
   pushcclosure(L, fn, 0);
   settable(L, addr::LUA_GLOBALSINDEX);
}
} // namespace lua

// ---- Settings ----------------------------------------------------------------

static char g_scripts_dir[MAX_PATH] = {};
static bool g_lua_error_test = false; // [Debug] LuaErrorTest=1 in gct.ini

static unsigned g_env_count = 0;
static bool g_scripts_pending = false;

void lua_bridge_init(const char* gct_dir, const char* ini_path)
{
   sprintf_s(g_scripts_dir, "%sscripts\\", gct_dir);
   g_lua_error_test = GetPrivateProfileIntA("Debug", "LuaErrorTest", 0, ini_path) != 0;
}

// ---- Functions Lua can call --------------------------------------------------
// Every global the mod adds starts with GCT_.

// GCT_Log(text): writes a line to gct.log.
static int __cdecl GCT_Log(lua_State* L)
{
   const char* text = lua::tostring(L, 1);
   log_line("[lua] %s", text ? text : "(not a string)");
   return 0;
}

// GCT_Version(): the mod version, for example "0.3.0".
static int __cdecl GCT_Version(lua_State* L)
{
   lua::pushstring(L, GCT_VERSION);
   return 1;
}

// GCT_Ping(): returns "pong". Shows the bridge works both ways.
static int __cdecl GCT_Ping(lua_State* L)
{
   lua::pushstring(L, "pong");
   return 1;
}

// ---- Networking ------------------------------------------------------------------
// Peer IDs go to Lua as strings: Lua numbers are floats here and would lose
// the digits of a Steam ID.

static bool parse_peer(const char* s, PeerId& out)
{
   if (!s || !*s) return false;
   for (const char* c = s; *c; c++)
      if (*c < '0' || *c > '9') return false;
   char* end = nullptr;
   out = strtoull(s, &end, 10);
   return *end == '\0';
}

// GCT_NetHost(): starts hosting. Returns true if hosting.
static int __cdecl GCT_NetHost(lua_State* L)
{
   lua::pushboolean(L, net_host() ? 1 : 0);
   return 1;
}

// GCT_NetJoin(address): joins a host. Local backend: the port, as a string.
static int __cdecl GCT_NetJoin(lua_State* L)
{
   const char* address = lua::tostring(L, 1);
   lua::pushboolean(L, address && net_join(address) ? 1 : 0);
   return 1;
}

// GCT_NetLeave(): disconnects from everyone.
static int __cdecl GCT_NetLeave(lua_State*)
{
   net_leave();
   return 0;
}

// GCT_NetIsHost(): true while hosting.
static int __cdecl GCT_NetIsHost(lua_State* L)
{
   lua::pushboolean(L, net_is_host() ? 1 : 0);
   return 1;
}

// GCT_NetSend(peer, text): sends text to one peer. Returns true if queued.
static int __cdecl GCT_NetSend(lua_State* L)
{
   PeerId peer = 0;
   const char* text = lua::tostring(L, 2);
   const bool ok = parse_peer(lua::tostring(L, 1), peer) && text && net_send_text(peer, text);
   lua::pushboolean(L, ok ? 1 : 0);
   return 1;
}

// Calls Lua's gct_on_net_event(kind, peer, text) for each waiting event, if
// the current environment defines it. Errors are logged, never thrown.
static void deliver_net_events(lua_State* L)
{
   for (int i = 0; i < 64; i++) {
      const int top = lua::gettop(L);
      lua::pushstring(L, "gct_on_net_event");
      lua::gettable(L, addr::LUA_GLOBALSINDEX);
      const bool has_handler = lua::type(L, -1) == addr::LUA_TFUNCTION;
      if (!has_handler) {
         lua::settop(L, top);
         return; // events wait until an environment with a handler runs
      }

      NetEvent e;
      if (!net_pop_event(e)) {
         lua::settop(L, top);
         return;
      }
      const char* kind = e.kind == NetEvent::Kind::Joined ? "joined"
                       : e.kind == NetEvent::Kind::Left   ? "left"
                                                          : "text";
      const std::string peer = std::to_string(e.peer);
      lua::pushstring(L, kind);
      lua::pushstring(L, peer.c_str());
      lua::pushlstring(L, e.text.data(), e.text.size());
      if (lua::pcall(L, 3, 0, 0) != 0) {
         const char* msg = lua::tostring(L, -1);
         log_line("Lua error in gct_on_net_event (the game keeps running): %s", msg ? msg : "(no message)");
      }
      lua::settop(L, top);
   }
}

// Stands in for Lua's _ALERT while the mod's own code runs, so its errors
// reach gct.log instead of disappearing.
static int __cdecl gct_alert(lua_State* L)
{
   const char* msg = lua::tostring(L, 1);
   log_line("Lua error (the game keeps running): %s", msg ? msg : "(no message)");
   return 0;
}

void lua_bridge_on_new_state(lua_State* L)
{
   if (!L) return;
   lua::resolve();

   lua::set_global_function(L, "GCT_Log", GCT_Log);
   lua::set_global_function(L, "GCT_Version", GCT_Version);
   lua::set_global_function(L, "GCT_Ping", GCT_Ping);
   lua::set_global_function(L, "GCT_NetHost", GCT_NetHost);
   lua::set_global_function(L, "GCT_NetJoin", GCT_NetJoin);
   lua::set_global_function(L, "GCT_NetLeave", GCT_NetLeave);
   lua::set_global_function(L, "GCT_NetSend", GCT_NetSend);
   lua::set_global_function(L, "GCT_NetIsHost", GCT_NetIsHost);

   ++g_env_count;
   g_scripts_pending = true;
   log_line("Lua environment #%u opened: registered GCT_ functions", g_env_count);
}

// ---- Running the mod's scripts -------------------------------------------------

// Runs Lua source with errors logged, never thrown at the game. The game's
// _ALERT is swapped out only for the length of this call, then put back.
static void run_protected(lua_State* L, const char* code, size_t size, const char* chunk_name)
{
   const int top = lua::gettop(L);

   lua::pushstring(L, "_ALERT");
   lua::gettable(L, addr::LUA_GLOBALSINDEX); // the game's _ALERT, kept at top + 1
   lua::set_global_function(L, "_ALERT", gct_alert);

   const int status = lua::dobuffer(L, code, size, chunk_name);

   lua::settop(L, top + 1);       // drop anything the chunk returned
   lua::pushstring(L, "_ALERT");
   lua::insert(L, -2);            // stack: "_ALERT", original
   lua::settable(L, addr::LUA_GLOBALSINDEX);
   lua::settop(L, top);

   if (status != 0) log_line("Script %s stopped early (status %d).", chunk_name, status);
}

static bool read_text_file(const char* path, std::vector<char>& out)
{
   FILE* f = nullptr;
   if (fopen_s(&f, path, "rb") != 0 || !f) return false;
   fseek(f, 0, SEEK_END);
   long size = ftell(f);
   fseek(f, 0, SEEK_SET);
   if (size < 0 || size > 1024 * 1024) {
      fclose(f);
      return false;
   }
   out.resize((size_t)size);
   bool ok = fread(out.data(), 1, out.size(), f) == out.size();
   fclose(f);
   return ok;
}

static void run_script_file(lua_State* L, const char* file_name)
{
   char path[MAX_PATH];
   sprintf_s(path, "%s%s", g_scripts_dir, file_name);

   std::vector<char> code;
   if (!read_text_file(path, code)) {
      log_line("Script not found or unreadable: gct\\scripts\\%s", file_name);
      return;
   }

   // A leading '@' makes Lua report errors as "scripts/shell.lua:12: ...".
   char chunk_name[MAX_PATH];
   sprintf_s(chunk_name, "@scripts/%s", file_name);
   log_line("Running gct\\scripts\\%s", file_name);
   run_protected(L, code.data(), code.size(), chunk_name);
}

void lua_bridge_on_frame(unsigned state_hash, lua_State* L)
{
   if (!L) return;
   if (!g_scripts_pending) {
      deliver_net_events(L);
      return;
   }
   g_scripts_pending = false;

   if (state_hash == addr::kStateHashShell) {
      run_script_file(L, "shell.lua");
   } else if (state_hash == addr::kStateHashMission) {
      run_script_file(L, "mission.lua");
   } else {
      return;
   }

   if (g_lua_error_test) {
      static const char kBroken[] =
         "GCT_Log(\"LuaErrorTest: calling a function that does not exist\")\n"
         "gct_function_that_does_not_exist()\n"
         "GCT_Log(\"LuaErrorTest: this line must never run\")\n";
      run_protected(L, kBroken, sizeof(kBroken) - 1, "@LuaErrorTest");
   }
}
