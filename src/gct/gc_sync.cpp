#include "gc_sync.hpp"

#include <cstdio>
#include <vector>

#include "../gc/value.hpp"
#include "../net/net.hpp"
#include "log.hpp"
#include "lua_api.hpp"

namespace {

struct ReadStats {
   size_t items = 0;
   size_t skipped = 0; // functions and other values that cannot be data
   bool too_big = false;
};

const gc::Limits kLimits;

// Copies the Lua value at stack index `idx` (absolute) into `out`. Values
// that are not data (functions, userdata, threads) are skipped and counted.
bool read_lua(lua_State* L, int idx, gc::Value& out, size_t depth, ReadStats& st)
{
   if (++st.items > kLimits.max_items || depth >= kLimits.max_depth) {
      st.too_big = true;
      return false;
   }
   switch (lua::type(L, idx)) {
   case addr::LUA_TNIL:
      out = gc::Value::nil();
      return true;
   case addr::LUA_TBOOLEAN:
      out = gc::Value::boolean(lua::toboolean(L, idx) != 0);
      return true;
   case addr::LUA_TNUMBER:
      out = gc::Value::num(lua::tonumber(L, idx));
      return true;
   case addr::LUA_TSTRING: {
      size_t len = 0;
      const char* s = lua::tolstring(L, idx, &len);
      if (!s || len > kLimits.max_string) {
         st.too_big = true;
         return false;
      }
      out = gc::Value::string(std::string(s, len));
      return true;
   }
   case addr::LUA_TTABLE: {
      if (!lua::checkstack(L, 4)) {
         st.too_big = true;
         return false;
      }
      out = gc::Value::table();
      lua::pushnil(L);
      while (lua::next(L, idx) != 0) {
         // Stack: ... key value. Keys are copied before anything reads them as
         // strings, so lua_next never sees a changed key.
         const int top = lua::gettop(L);
         const int kt = lua::type(L, top - 1);
         gc::Value k, v;
         const bool key_ok = (kt == addr::LUA_TNUMBER || kt == addr::LUA_TSTRING) &&
                             read_lua(L, top - 1, k, depth + 1, st);
         const int vt = lua::type(L, top);
         const bool data = vt == addr::LUA_TNIL || vt == addr::LUA_TBOOLEAN || vt == addr::LUA_TNUMBER ||
                           vt == addr::LUA_TSTRING || vt == addr::LUA_TTABLE;
         if (key_ok && data && read_lua(L, top, v, depth + 1, st)) {
            out.entries.push_back(gc::Entry{std::move(k), std::move(v)});
         } else if (st.too_big) {
            lua::settop(L, top - 2); // drop key and value: the table walk ends here
            return false;
         } else {
            ++st.skipped;
         }
         lua::settop(L, top - 1); // keep the key for lua_next
      }
      return true;
   }
   default:
      ++st.skipped;
      out = gc::Value::nil();
      return true;
   }
}

// Builds the Lua version of a checked Value on top of the stack.
bool push_lua(lua_State* L, const gc::Value& v, size_t depth)
{
   if (depth >= kLimits.max_depth || !lua::checkstack(L, 4)) return false;
   switch (v.kind) {
   case gc::Value::Kind::Nil: lua::pushnil(L); return true;
   case gc::Value::Kind::False: lua::pushboolean(L, 0); return true;
   case gc::Value::Kind::True: lua::pushboolean(L, 1); return true;
   case gc::Value::Kind::Number: lua::pushnumber(L, v.number); return true;
   case gc::Value::Kind::String: lua::pushlstring(L, v.str.data(), v.str.size()); return true;
   case gc::Value::Kind::Table: {
      lua::newtable(L);
      const int t = lua::gettop(L);
      for (const gc::Entry& e : v.entries) {
         if (!push_lua(L, e.key, depth + 1)) return false;
         if (!push_lua(L, e.value, depth + 1)) return false;
         lua::rawset(L, t);
      }
      return true;
   }
   }
   return false;
}

gc::Value g_pending;        // the newest galaxy from the host, not yet applied
bool g_has_pending = false;

void on_snapshot(PeerId host, const std::vector<uint8_t>& bytes, uint64_t checksum)
{
   gc::Value state;
   if (!gc::decode(bytes.data(), bytes.size(), state, kLimits) || state.kind != gc::Value::Kind::Table) {
      log_line("GC: snapshot from host %llu is not valid galaxy data, ignored", (unsigned long long)host);
      return;
   }
   float count = 0;
   for (const auto& [k, v] : state.entries)
      if (k.kind == gc::Value::Kind::String && k.str == "n" && v.kind == gc::Value::Kind::Number) count = v.number;
   log_line("GC: received the galaxy from host %llu: %u bytes, %d values, checksum %016llx, valid",
            (unsigned long long)host, (unsigned)bytes.size(), (int)count, (unsigned long long)checksum);
   g_pending = std::move(state);
   g_has_pending = true; // applied on the next frame in the shell
}

} // namespace

void gc_sync_init()
{
   net_set_snapshot_handler(on_snapshot);
}

void gc_sync_on_save_metagame(lua_State* L)
{
   const int n = lua::gettop(L);

   // The state is the call's arguments 1..n, stored as {[1]=..., ..., n=n}.
   gc::Value state = gc::Value::table();
   ReadStats st;
   for (int i = 1; i <= n; i++) {
      gc::Value v;
      if (!read_lua(L, i, v, 1, st)) break;
      state.entries.push_back(gc::Entry{gc::Value::num((float)i), std::move(v)});
   }
   state.entries.push_back(gc::Entry{gc::Value::string("n"), gc::Value::num((float)n)});

   std::vector<uint8_t> bytes;
   if (st.too_big || !gc::encode(state, bytes, kLimits)) {
      log_line("GC: the Galactic Conquest state is over the mod's size limits; not sent");
      return;
   }
   const uint64_t sum = gc::checksum(bytes.data(), bytes.size());
   log_line("GC: galaxy saved by the game: %d values, %u bytes, checksum %016llx%s", n, (unsigned)bytes.size(),
            (unsigned long long)sum, st.skipped ? " (non-data values skipped)" : "");
   if (net_is_host()) net_set_host_snapshot(bytes, sum);
}

void gc_sync_on_frame(unsigned state_hash, lua_State* L)
{
   if (!g_has_pending || state_hash != addr::kStateHashShell) return;

   const int top = lua::gettop(L);
   lua::pushstring(L, "gct_apply_galaxy");
   lua::gettable(L, addr::LUA_GLOBALSINDEX);
   if (lua::type(L, -1) != addr::LUA_TFUNCTION) {
      lua::settop(L, top); // shell.lua has not defined it (yet)
      return;
   }
   g_has_pending = false;
   if (!push_lua(L, g_pending, 0)) {
      log_line("GC: could not build the galaxy in Lua, not applied");
      lua::settop(L, top);
      return;
   }
   log_line("GC: applying the host's galaxy");
   if (lua::pcall(L, 1, 0, 0) != 0) {
      const char* msg = lua::tostring(L, -1);
      log_line("Lua error in gct_apply_galaxy (the game keeps running): %s", msg ? msg : "(no message)");
   }
   lua::settop(L, top);
}
