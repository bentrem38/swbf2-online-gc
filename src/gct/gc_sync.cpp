#include "gc_sync.hpp"

#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "../gc/value.hpp"
#include "../net/net.hpp"
#include "../net/wire.hpp"
#include "log.hpp"
#include "lua_api.hpp"

namespace {

struct ReadStats {
   size_t items = 0;
   size_t skipped = 0; // functions and other values that cannot be data
   bool too_big = false;
};

const gc::Limits kLimits;

// Turn and action messages are small: tighter limits than a whole galaxy.
gc::Limits control_limits()
{
   gc::Limits l;
   l.max_depth = 6;
   l.max_items = 1024;
   l.max_string = 256;
   l.max_bytes = wire::kMaxControl;
   return l;
}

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

// ---- Control messages (5c) ---------------------------------------------------

struct ControlMsg {
   PeerId from;
   gc::Value value;
};
std::deque<ControlMsg> g_control;
constexpr size_t kMaxControlQueue = 256;

void on_control(PeerId from, const std::vector<uint8_t>& bytes)
{
   gc::Value v;
   if (!gc::decode(bytes.data(), bytes.size(), v, control_limits()) || v.kind != gc::Value::Kind::Table) {
      log_line("GC: dropped a control message from %llu: not valid data", (unsigned long long)from);
      return;
   }
   if (g_control.size() >= kMaxControlQueue) {
      log_line("GC: control queue full, dropping the oldest message");
      g_control.pop_front();
   }
   g_control.push_back({from, std::move(v)});
}

// Values Lua keeps across shell restarts (each battle and each galaxy load
// restarts the shell and wipes its Lua state). Data only, like messages.
std::map<std::string, gc::Value> g_keep;
constexpr size_t kMaxKeep = 32;

bool parse_peer(const char* s, PeerId& out)
{
   if (!s || !*s) return false;
   for (const char* c = s; *c; c++)
      if (*c < '0' || *c > '9') return false;
   out = strtoull(s, nullptr, 10);
   return true;
}

// Reads the Lua value at idx into an encoded control message.
bool encode_arg(lua_State* L, int idx, std::vector<uint8_t>& out)
{
   gc::Value v;
   ReadStats st;
   if (lua::type(L, idx) != addr::LUA_TTABLE || !read_lua(L, idx, v, 0, st)) return false;
   return gc::encode(v, out, control_limits());
}

// GCT_GcSend(target, msg): target is a peer ID string, or "all" (host only).
int __cdecl GCT_GcSend(lua_State* L)
{
   const char* target = lua::tostring(L, 1);
   std::vector<uint8_t> bytes;
   bool ok = false;
   if (target && encode_arg(L, 2, bytes)) {
      PeerId peer = 0;
      if (strcmp(target, "all") == 0)
         ok = net_broadcast_control(bytes) >= 0;
      else if (parse_peer(target, peer))
         ok = net_send_control(peer, bytes);
   }
   lua::pushboolean(L, ok ? 1 : 0);
   return 1;
}

// GCT_KeepSet(name, value): remembers a data value for the rest of the session.
int __cdecl GCT_KeepSet(lua_State* L)
{
   size_t len = 0;
   const char* name = lua::type(L, 1) == addr::LUA_TSTRING ? lua::tolstring(L, 1, &len) : nullptr;
   if (!name || len == 0 || len > 32) return 0;
   gc::Value v;
   ReadStats st;
   if (!read_lua(L, 2, v, 0, st)) return 0;
   std::vector<uint8_t> check;
   if (!gc::encode(v, check, control_limits())) return 0;
   if (g_keep.size() >= kMaxKeep && !g_keep.count(name)) return 0;
   g_keep[std::string(name, len)] = std::move(v);
   return 0;
}

// GCT_KeepGet(name): the value stored with GCT_KeepSet, or nil.
int __cdecl GCT_KeepGet(lua_State* L)
{
   size_t len = 0;
   const char* name = lua::type(L, 1) == addr::LUA_TSTRING ? lua::tolstring(L, 1, &len) : nullptr;
   auto it = name ? g_keep.find(std::string(name, len)) : g_keep.end();
   if (it == g_keep.end() || !push_lua(L, it->second, 0)) lua::pushnil(L);
   return 1;
}

// GCT_NetSelf(): this player's ID as a string.
int __cdecl GCT_NetSelf(lua_State* L)
{
   const std::string id = std::to_string(net_self_id());
   lua::pushstring(L, id.c_str());
   return 1;
}

// GCT_NetName(id): a display name safe to show on screen.
int __cdecl GCT_NetName(lua_State* L)
{
   PeerId peer = 0;
   const std::string name = parse_peer(lua::tostring(L, 1), peer) ? net_display_name(peer) : "Player";
   lua::pushstring(L, name.c_str());
   return 1;
}

// ---- Live galaxy deltas (5d) -------------------------------------------------
// The host's Lua hands over the shared galaxy values ~10 times a second. Only
// values whose encoding changed are sent, so nothing goes out while nothing
// happens. Players apply them in place and compare checksums.

constexpr int kStateValues = 26;
std::vector<uint8_t> g_last_sent[kStateValues + 1]; // encoding of each value as last sent
uint32_t g_delta_seq = 0;

// The value at index i of a {[1]=..., n=26} table, or nil.
const gc::Value* tuple_at(const gc::Value& t, int i)
{
   for (const gc::Entry& e : t.entries)
      if (e.key.kind == gc::Value::Kind::Number && e.key.number == (float)i) return &e.value;
   return nullptr;
}

bool encode_tuple(const gc::Value& t, std::vector<uint8_t> (&parts)[kStateValues + 1], uint64_t& sum)
{
   std::vector<uint8_t> all;
   for (int i = 1; i <= kStateValues; i++) {
      const gc::Value* v = tuple_at(t, i);
      if (!gc::encode(v ? *v : gc::Value::nil(), parts[i], kLimits)) return false;
      all.insert(all.end(), parts[i].begin(), parts[i].end());
   }
   sum = gc::checksum(all.data(), all.size());
   return true;
}

std::string hex64(uint64_t v)
{
   char buf[17];
   snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)v);
   return buf;
}

bool read_tuple(lua_State* L, int idx, gc::Value& out)
{
   ReadStats st;
   return lua::type(L, idx) == addr::LUA_TTABLE && read_lua(L, idx, out, 0, st);
}

// GCT_GcChecksum(state): checksum of the 26 shared values, as a hex string.
int __cdecl GCT_GcChecksum(lua_State* L)
{
   gc::Value t;
   std::vector<uint8_t> parts[kStateValues + 1];
   uint64_t sum = 0;
   if (!read_tuple(L, 1, t) || !encode_tuple(t, parts, sum)) {
      lua::pushnil(L);
      return 1;
   }
   lua::pushstring(L, hex64(sum).c_str());
   return 1;
}

// GCT_GcSyncState(state): host only. Sends the values that changed since the
// last call to every player. Returns the number of values sent.
int __cdecl GCT_GcSyncState(lua_State* L)
{
   gc::Value t;
   std::vector<uint8_t> parts[kStateValues + 1];
   uint64_t sum = 0;
   int changed = 0;
   if (net_is_host() && read_tuple(L, 1, t) && encode_tuple(t, parts, sum)) {
      gc::Value values = gc::Value::table();
      gc::Value cleared = gc::Value::table(); // values that became nil (a table cannot hold nil)
      for (int i = 1; i <= kStateValues; i++) {
         if (parts[i] == g_last_sent[i]) continue;
         const gc::Value* v = tuple_at(t, i);
         if (v && v->kind != gc::Value::Kind::Nil)
            values.entries.push_back(gc::Entry{gc::Value::num((float)i), *v});
         else
            cleared.entries.push_back(gc::Entry{gc::Value::num((float)i), gc::Value::boolean(true)});
         ++changed;
      }
      if (changed) {
         gc::Value msg = gc::Value::table();
         msg.entries.push_back(gc::Entry{gc::Value::string("kind"), gc::Value::string("delta")});
         msg.entries.push_back(gc::Entry{gc::Value::string("seq"), gc::Value::num((float)++g_delta_seq)});
         msg.entries.push_back(gc::Entry{gc::Value::string("sum"), gc::Value::string(hex64(sum))});
         msg.entries.push_back(gc::Entry{gc::Value::string("values"), std::move(values)});
         msg.entries.push_back(gc::Entry{gc::Value::string("cleared"), std::move(cleared)});
         std::vector<uint8_t> bytes;
         if (gc::encode(msg, bytes, control_limits())) {
            net_broadcast_control(bytes);
            for (int i = 1; i <= kStateValues; i++) g_last_sent[i] = parts[i];
            log_line("GC: delta %u sent: %d value(s) changed, checksum %s", g_delta_seq, changed, hex64(sum).c_str());
         } else {
            log_line("GC: a delta was too large to send; players will resync");
            changed = 0;
         }
      }
   }
   lua::pushnumber(L, (float)changed);
   return 1;
}

uint64_t g_next_tick_us = 0;

uint64_t now_us()
{
   using namespace std::chrono;
   return (uint64_t)duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

// Calls Lua's gct_on_frame() about 10 times a second, if it is defined.
void tick_lua(lua_State* L)
{
   const uint64_t t = now_us();
   if (t < g_next_tick_us) return;
   g_next_tick_us = t + 100 * 1000;
   const int top = lua::gettop(L);
   lua::pushstring(L, "gct_on_frame");
   lua::gettable(L, addr::LUA_GLOBALSINDEX);
   if (lua::type(L, -1) == addr::LUA_TFUNCTION && lua::pcall(L, 0, 0, 0) != 0) {
      const char* msg = lua::tostring(L, -1);
      log_line("Lua error in gct_on_frame (the game keeps running): %s", msg ? msg : "(no message)");
   }
   lua::settop(L, top);
}

void deliver_control(lua_State* L)
{
   for (int i = 0; i < 32 && !g_control.empty(); i++) {
      const int top = lua::gettop(L);
      lua::pushstring(L, "gct_on_gc_message");
      lua::gettable(L, addr::LUA_GLOBALSINDEX);
      if (lua::type(L, -1) != addr::LUA_TFUNCTION) {
         lua::settop(L, top);
         return;
      }
      ControlMsg m = std::move(g_control.front());
      g_control.pop_front();
      const std::string from = std::to_string(m.from);
      lua::pushstring(L, from.c_str());
      if (!push_lua(L, m.value, 0)) {
         lua::settop(L, top);
         continue;
      }
      if (lua::pcall(L, 2, 0, 0) != 0) {
         const char* msg = lua::tostring(L, -1);
         log_line("Lua error in gct_on_gc_message (the game keeps running): %s", msg ? msg : "(no message)");
      }
      lua::settop(L, top);
   }
}

} // namespace

void gc_sync_init()
{
   net_set_snapshot_handler(on_snapshot);
   net_set_control_handler(on_control);
}

void gc_sync_register(lua_State* L)
{
   lua::set_global_function(L, "GCT_GcSend", GCT_GcSend);
   lua::set_global_function(L, "GCT_KeepSet", GCT_KeepSet);
   lua::set_global_function(L, "GCT_KeepGet", GCT_KeepGet);
   lua::set_global_function(L, "GCT_NetSelf", GCT_NetSelf);
   lua::set_global_function(L, "GCT_NetName", GCT_NetName);
   lua::set_global_function(L, "GCT_GcChecksum", GCT_GcChecksum);
   lua::set_global_function(L, "GCT_GcSyncState", GCT_GcSyncState);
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
   if (state_hash != addr::kStateHashShell) return;
   // A waiting galaxy goes first: messages sent after it belong to the shell
   // that opens once it is loaded, so they wait until then.
   if (!g_has_pending) {
      deliver_control(L);
      tick_lua(L);
      return;
   }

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
