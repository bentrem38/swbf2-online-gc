#pragma once

// The game's own Lua 5.0 functions, as pointers into the .exe. The mod never
// brings its own copy of Lua: two copies would not share state.
// Call lua::resolve() once g_exe_base is set (lua_bridge does this).

#include <cstddef>
#include <cstring>

#include "game_addrs.hpp"
#include "lua_bridge.hpp"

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
using next_t = int(__cdecl*)(lua_State*, int);
using tonumber_t = float(__cdecl*)(lua_State*, int);
using toboolean_t = int(__cdecl*)(lua_State*, int);
using newtable_t = void(__cdecl*)(lua_State*);
using rawset_t = void(__cdecl*)(lua_State*, int);
using checkstack_t = int(__cdecl*)(lua_State*, int);
using pushnumber_t = void(__cdecl*)(lua_State*, float);

inline gettop_t gettop;
inline settop_t settop;
inline insert_t insert;
inline gettable_t gettable;
inline settable_t settable;
inline pushlstring_t pushlstring;
inline pushcclosure_t pushcclosure;
inline tostring_t tostring;
inline dobuffer_t dobuffer;
inline pushnil_t pushnil;
inline pushboolean_t pushboolean;
inline type_t type;
inline pcall_t pcall;
inline next_t next;
inline tonumber_t tonumber;
inline toboolean_t toboolean;
inline newtable_t newtable;
inline rawset_t rawset;
inline checkstack_t checkstack;
inline pushnumber_t pushnumber;

inline void resolve()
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
   next = game_ptr<next_t>(addr::lua_next);
   tonumber = game_ptr<tonumber_t>(addr::lua_tonumber);
   toboolean = game_ptr<toboolean_t>(addr::lua_toboolean);
   newtable = game_ptr<newtable_t>(addr::lua_newtable);
   rawset = game_ptr<rawset_t>(addr::lua_rawset);
   checkstack = game_ptr<checkstack_t>(addr::lua_checkstack);
   pushnumber = game_ptr<pushnumber_t>(addr::lua_pushnumber);
}

// Steam's lua_tostring gives no length; Lua keeps it just before the
// characters (TString len at data - 4), as BF2GameExt also reads it.
inline const char* tolstring(lua_State* L, int idx, size_t* len)
{
   const char* s = tostring(L, idx);
#ifdef GCT_LUA_TEST
   *len = s ? strlen(s) : 0; // the desktop test build's Lua has a different string header
#else
   *len = s ? *(const size_t*)(s - 4) : 0;
#endif
   return s;
}

inline void pushstring(lua_State* L, const char* s)
{
   pushlstring(L, s, strlen(s));
}

inline void set_global_function(lua_State* L, const char* name, lua_CFunction fn)
{
   pushstring(L, name);
   pushcclosure(L, fn, 0);
   settable(L, addr::LUA_GLOBALSINDEX);
}
} // namespace lua
