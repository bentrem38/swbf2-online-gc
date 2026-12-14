#include "lua_bridge.hpp"

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>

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

static gettop_t gettop;
static settop_t settop;
static insert_t insert;
static gettable_t gettable;
static settable_t settable;
static pushlstring_t pushlstring;
static pushcclosure_t pushcclosure;
static tostring_t tostring;
static dobuffer_t dobuffer;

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

   ++g_env_count;
   g_scripts_pending = true;
   log_line("Lua environment #%u opened: registered GCT_Log, GCT_Version, GCT_Ping", g_env_count);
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
   if (!g_scripts_pending || !L) return;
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
