#include "steam_transport.hpp"

#include <windows.h>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>

#include "../gct/log.hpp"
#include "../gct/version.hpp"
#include "wire.hpp"

// ---- The pieces of the Steam API the mod uses -------------------------------
// Signatures follow the Steamworks SDK 1.39 flat API (steam_api.dll of
// December 2016, the one the game ships). A CSteamID is passed and returned
// as its 64-bit value. All functions are __cdecl.

namespace steam {

constexpr int kChannel = 17;                  // the mod's own P2P channel
constexpr int k_EP2PSendReliable = 2;
constexpr int k_ELobbyTypeFriendsOnly = 1;
constexpr int k_EResultOK = 1;
constexpr int k_EChatRoomEnterResponseSuccess = 1;
constexpr int k_EFriendFlagImmediate = 4;
constexpr int k_iLobbyEnter = 504;            // LobbyEnter_t
constexpr int k_iLobbyCreated = 513;          // LobbyCreated_t

// Callback structs use 8-byte packing on Windows.
#pragma pack(push, 8)
struct LobbyCreated_t {
   int m_eResult;
   uint64_t m_ulSteamIDLobby;
};
struct LobbyEnter_t {
   uint64_t m_ulSteamIDLobby;
   uint32_t m_rgfChatPermissions;
   bool m_bLocked;
   uint32_t m_EChatRoomEnterResponse;
};
struct P2PSessionState_t {
   uint8_t m_bConnectionActive;
   uint8_t m_bConnecting;
   uint8_t m_eP2PSessionError;
   uint8_t m_bUsingRelay;
   int32_t m_nBytesQueuedForSend;
   int32_t m_nPacketsQueuedForSend;
   uint32_t m_nRemoteIP;
   uint16_t m_nRemotePort;
};
struct FriendGameInfo_t {
   uint64_t m_gameID;
   uint32_t m_unGameIP;
   uint16_t m_usGamePort;
   uint16_t m_usQueryPort;
   uint64_t m_steamIDLobby;
};
#pragma pack(pop)
static_assert(sizeof(LobbyCreated_t) == 16, "LobbyCreated_t layout");
static_assert(sizeof(LobbyEnter_t) == 24, "LobbyEnter_t layout");
static_assert(sizeof(FriendGameInfo_t) == 24, "FriendGameInfo_t layout");

using SteamClient_t = void*(__cdecl*)();
using GetHandle_t = int(__cdecl*)();
using GetInterface_t = intptr_t(__cdecl*)(intptr_t client, int user, int pipe, const char* version);
using GetUtils_t = intptr_t(__cdecl*)(intptr_t client, int pipe, const char* version);

using CreateLobby_t = uint64_t(__cdecl*)(intptr_t, int type, int max_members);
using JoinLobby_t = uint64_t(__cdecl*)(intptr_t, uint64_t lobby);
using LeaveLobby_t = void(__cdecl*)(intptr_t, uint64_t lobby);
using GetNumLobbyMembers_t = int(__cdecl*)(intptr_t, uint64_t lobby);
using GetLobbyMemberByIndex_t = uint64_t(__cdecl*)(intptr_t, uint64_t lobby, int index);
using GetLobbyOwner_t = uint64_t(__cdecl*)(intptr_t, uint64_t lobby);
using SetLobbyData_t = bool(__cdecl*)(intptr_t, uint64_t lobby, const char* key, const char* value);
using GetLobbyData_t = const char*(__cdecl*)(intptr_t, uint64_t lobby, const char* key);

using SendP2PPacket_t = bool(__cdecl*)(intptr_t, uint64_t to, const void* data, uint32_t size, int type, int channel);
using IsP2PPacketAvailable_t = bool(__cdecl*)(intptr_t, uint32_t* size, int channel);
using ReadP2PPacket_t = bool(__cdecl*)(intptr_t, void* dest, uint32_t cap, uint32_t* size, uint64_t* from, int channel);
using AcceptP2PSession_t = bool(__cdecl*)(intptr_t, uint64_t user);
using CloseP2PSession_t = bool(__cdecl*)(intptr_t, uint64_t user);
using AllowP2PPacketRelay_t = bool(__cdecl*)(intptr_t, bool allow);
using GetP2PSessionState_t = bool(__cdecl*)(intptr_t, uint64_t user, P2PSessionState_t* state);

using IsAPICallCompleted_t = bool(__cdecl*)(intptr_t, uint64_t call, bool* failed);
using GetAPICallResult_t = bool(__cdecl*)(intptr_t, uint64_t call, void* out, int size, int expected_id, bool* failed);
using GetAppID_t = uint32_t(__cdecl*)(intptr_t);
using GetSteamID_t = uint64_t(__cdecl*)(intptr_t);
using GetFriendCount_t = int(__cdecl*)(intptr_t, int flags);
using GetFriendByIndex_t = uint64_t(__cdecl*)(intptr_t, int index, int flags);
using GetFriendGamePlayed_t = bool(__cdecl*)(intptr_t, uint64_t user, FriendGameInfo_t* info);
using GetFriendPersonaName_t = const char*(__cdecl*)(intptr_t, uint64_t user);
using GetPersonaName_t = const char*(__cdecl*)(intptr_t);

struct Api {
   bool loaded = false;
   intptr_t mm = 0, net = 0, utils = 0, user = 0, friends = 0;
   CreateLobby_t CreateLobby;
   JoinLobby_t JoinLobby;
   LeaveLobby_t LeaveLobby;
   GetNumLobbyMembers_t GetNumLobbyMembers;
   GetLobbyMemberByIndex_t GetLobbyMemberByIndex;
   GetLobbyOwner_t GetLobbyOwner;
   SetLobbyData_t SetLobbyData;
   GetLobbyData_t GetLobbyData;
   SendP2PPacket_t SendP2PPacket;
   IsP2PPacketAvailable_t IsP2PPacketAvailable;
   ReadP2PPacket_t ReadP2PPacket;
   AcceptP2PSession_t AcceptP2PSessionWithUser;
   CloseP2PSession_t CloseP2PSessionWithUser;
   AllowP2PPacketRelay_t AllowP2PPacketRelay;
   GetP2PSessionState_t GetP2PSessionState;
   IsAPICallCompleted_t IsAPICallCompleted;
   GetAPICallResult_t GetAPICallResult;
   GetAppID_t GetAppID;
   GetSteamID_t GetSteamID;
   GetFriendCount_t GetFriendCount;
   GetFriendByIndex_t GetFriendByIndex;
   GetFriendGamePlayed_t GetFriendGamePlayed;
   GetFriendPersonaName_t GetFriendPersonaName;
   GetPersonaName_t GetPersonaName;
};

static Api g_api;

template <class T>
static bool get(HMODULE dll, const char* name, T& out)
{
   out = (T)GetProcAddress(dll, name);
   if (!out) log_line("Steam: steam_api.dll has no %s", name);
   return out != nullptr;
}

// Loads everything once. Only called from the main thread after the game has
// started Steam.
static bool load()
{
   static bool tried = false;
   if (tried) return g_api.loaded;
   tried = true;

   HMODULE dll = GetModuleHandleA("steam_api.dll");
   if (!dll) {
      log_line("Steam: steam_api.dll is not loaded");
      return false;
   }

   SteamClient_t SteamClient;
   GetHandle_t GetHSteamUser, GetHSteamPipe;
   GetInterface_t GetMM, GetNet, GetUser, GetFriends;
   GetUtils_t GetUtils;
   bool ok = get(dll, "SteamClient", SteamClient) && get(dll, "SteamAPI_GetHSteamUser", GetHSteamUser) &&
             get(dll, "SteamAPI_GetHSteamPipe", GetHSteamPipe) &&
             get(dll, "SteamAPI_ISteamClient_GetISteamMatchmaking", GetMM) &&
             get(dll, "SteamAPI_ISteamClient_GetISteamNetworking", GetNet) &&
             get(dll, "SteamAPI_ISteamClient_GetISteamUser", GetUser) &&
             get(dll, "SteamAPI_ISteamClient_GetISteamFriends", GetFriends) &&
             get(dll, "SteamAPI_ISteamClient_GetISteamUtils", GetUtils);

   Api& a = g_api;
   ok = ok && get(dll, "SteamAPI_ISteamMatchmaking_CreateLobby", a.CreateLobby) &&
        get(dll, "SteamAPI_ISteamMatchmaking_JoinLobby", a.JoinLobby) &&
        get(dll, "SteamAPI_ISteamMatchmaking_LeaveLobby", a.LeaveLobby) &&
        get(dll, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", a.GetNumLobbyMembers) &&
        get(dll, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", a.GetLobbyMemberByIndex) &&
        get(dll, "SteamAPI_ISteamMatchmaking_GetLobbyOwner", a.GetLobbyOwner) &&
        get(dll, "SteamAPI_ISteamMatchmaking_SetLobbyData", a.SetLobbyData) &&
        get(dll, "SteamAPI_ISteamMatchmaking_GetLobbyData", a.GetLobbyData) &&
        get(dll, "SteamAPI_ISteamNetworking_SendP2PPacket", a.SendP2PPacket) &&
        get(dll, "SteamAPI_ISteamNetworking_IsP2PPacketAvailable", a.IsP2PPacketAvailable) &&
        get(dll, "SteamAPI_ISteamNetworking_ReadP2PPacket", a.ReadP2PPacket) &&
        get(dll, "SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser", a.AcceptP2PSessionWithUser) &&
        get(dll, "SteamAPI_ISteamNetworking_CloseP2PSessionWithUser", a.CloseP2PSessionWithUser) &&
        get(dll, "SteamAPI_ISteamNetworking_AllowP2PPacketRelay", a.AllowP2PPacketRelay) &&
        get(dll, "SteamAPI_ISteamNetworking_GetP2PSessionState", a.GetP2PSessionState) &&
        get(dll, "SteamAPI_ISteamUtils_IsAPICallCompleted", a.IsAPICallCompleted) &&
        get(dll, "SteamAPI_ISteamUtils_GetAPICallResult", a.GetAPICallResult) &&
        get(dll, "SteamAPI_ISteamUtils_GetAppID", a.GetAppID) &&
        get(dll, "SteamAPI_ISteamUser_GetSteamID", a.GetSteamID) &&
        get(dll, "SteamAPI_ISteamFriends_GetFriendCount", a.GetFriendCount) &&
        get(dll, "SteamAPI_ISteamFriends_GetFriendByIndex", a.GetFriendByIndex) &&
        get(dll, "SteamAPI_ISteamFriends_GetFriendGamePlayed", a.GetFriendGamePlayed) &&
        get(dll, "SteamAPI_ISteamFriends_GetFriendPersonaName", a.GetFriendPersonaName) &&
        get(dll, "SteamAPI_ISteamFriends_GetPersonaName", a.GetPersonaName);
   if (!ok) return false;

   const intptr_t client = (intptr_t)SteamClient();
   const int user = GetHSteamUser(), pipe = GetHSteamPipe();
   if (!client || !user || !pipe) {
      log_line("Steam: Steam is not running for this game");
      return false;
   }
   // The same interface versions the game itself asks for.
   a.mm = GetMM(client, user, pipe, "SteamMatchMaking009");
   a.net = GetNet(client, user, pipe, "SteamNetworking005");
   a.user = GetUser(client, user, pipe, "SteamUser019");
   a.friends = GetFriends(client, user, pipe, "SteamFriends015");
   a.utils = GetUtils(client, pipe, "SteamUtils008");
   if (!a.mm || !a.net || !a.user || !a.friends || !a.utils) {
      log_line("Steam: an interface version was refused (matchmaking %d, networking %d, user %d, "
               "friends %d, utils %d)", a.mm != 0, a.net != 0, a.user != 0, a.friends != 0, a.utils != 0);
      return false;
   }
   a.AllowP2PPacketRelay(a.net, true);
   a.loaded = true;
   log_line("Steam: ready (app %u, user %llu)", a.GetAppID(a.utils), (unsigned long long)a.GetSteamID(a.user));
   return true;
}

} // namespace steam

using steam::g_api;

static uint64_t now_us()
{
   using namespace std::chrono;
   return (uint64_t)duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------------

SteamTransport::SteamTransport(int max_players) : max_players_(max_players) {}

SteamTransport::~SteamTransport()
{
   leave_lobby();
}

PeerId SteamTransport::self_id() const
{
   return g_api.loaded ? g_api.GetSteamID(g_api.user) : 0;
}

std::string SteamTransport::peer_name(PeerId peer) const
{
   if (!g_api.loaded) return {};
   const char* n = peer == self_id() ? g_api.GetPersonaName(g_api.friends)
                                     : g_api.GetFriendPersonaName(g_api.friends, peer);
   return n ? n : "";
}

bool SteamTransport::available()
{
   return steam::load();
}

void SteamTransport::fail(const char* what)
{
   log_line("Steam: %s", what);
   state_ = State::Idle;
   call_ = 0;
   if (lobby_) g_api.LeaveLobby(g_api.mm, lobby_);
   lobby_ = 0;
}

bool SteamTransport::create_lobby()
{
   if (active() || !steam::load()) return false;
   self_ = g_api.GetSteamID(g_api.user);
   call_ = g_api.CreateLobby(g_api.mm, steam::k_ELobbyTypeFriendsOnly, max_players_);
   if (!call_) {
      log_line("Steam: CreateLobby was refused");
      return false;
   }
   state_ = State::Creating;
   return true;
}

bool SteamTransport::join_lobby(const std::string& address)
{
   if (active() || !steam::load()) return false;
   self_ = g_api.GetSteamID(g_api.user);

   uint64_t lobby = 0;
   if (address == "friend") {
      // The first friend playing this game who is in a lobby.
      const uint32_t app = g_api.GetAppID(g_api.utils);
      const int n = g_api.GetFriendCount(g_api.friends, steam::k_EFriendFlagImmediate);
      for (int i = 0; i < n && !lobby; i++) {
         const uint64_t f = g_api.GetFriendByIndex(g_api.friends, i, steam::k_EFriendFlagImmediate);
         steam::FriendGameInfo_t info{};
         if (g_api.GetFriendGamePlayed(g_api.friends, f, &info) && (uint32_t)(info.m_gameID & 0xFFFFFF) == app &&
             info.m_steamIDLobby)
            lobby = info.m_steamIDLobby;
      }
      if (!lobby) {
         log_line("Steam: no friend is in a lobby for this game right now");
         return false;
      }
   } else {
      char* end = nullptr;
      lobby = strtoull(address.c_str(), &end, 10);
      if (address.empty() || *end != '\0' || !lobby) return false;
   }

   call_ = g_api.JoinLobby(g_api.mm, lobby);
   if (!call_) {
      log_line("Steam: JoinLobby was refused");
      return false;
   }
   log_line("Steam: joining lobby %llu", (unsigned long long)lobby);
   state_ = State::Joining;
   return true;
}

void SteamTransport::leave_lobby()
{
   if (!g_api.loaded) return;
   for (PeerId p : peers_) g_api.CloseP2PSessionWithUser(g_api.net, p);
   peers_.clear();
   kicked_.clear();
   if (lobby_) g_api.LeaveLobby(g_api.mm, lobby_);
   lobby_ = 0;
   host_ = 0;
   call_ = 0;
   state_ = State::Idle;
   pending_.clear();
}

bool SteamTransport::send(PeerId peer, const uint8_t* data, size_t size, bool)
{
   if (!g_api.loaded || !peers_.count(peer) || size > wire::kMaxMessage) return false;
   return g_api.SendP2PPacket(g_api.net, peer, data, (uint32_t)size, steam::k_EP2PSendReliable, steam::kChannel);
}

void SteamTransport::kick(PeerId peer, const char* why)
{
   if (!peers_.count(peer)) return;
   if (state_ == State::Joined) {
      // A client cannot remove the host; it leaves instead.
      log_line("Steam: leaving the lobby: the host %s", why);
      leave_lobby();
      pending_.push_back({TransportEvent::Kind::Disconnected, peer, {}, why});
      return;
   }
   drop_peer(peer, why, pending_);
}

void SteamTransport::drop_peer(PeerId peer, const std::string& reason, std::vector<TransportEvent>& out)
{
   if (!peers_.erase(peer)) return;
   kicked_.insert(peer); // ignored until it leaves the lobby
   g_api.CloseP2PSessionWithUser(g_api.net, peer);
   out.push_back({TransportEvent::Kind::Disconnected, peer, {}, reason});
}

void SteamTransport::sync_members(std::vector<TransportEvent>& out)
{
   std::set<PeerId> members;
   const int n = g_api.GetNumLobbyMembers(g_api.mm, lobby_);
   for (int i = 0; i < n; i++) {
      const uint64_t m = g_api.GetLobbyMemberByIndex(g_api.mm, lobby_, i);
      if (m && m != self_) members.insert(m);
   }

   if (state_ == State::Hosting) {
      for (PeerId m : members) {
         if (peers_.count(m) || kicked_.count(m)) continue;
         if ((int)peers_.size() + 1 >= max_players_) continue;
         peers_.insert(m);
         g_api.AcceptP2PSessionWithUser(g_api.net, m);
         out.push_back({TransportEvent::Kind::Connected, m, {}, {}});
      }
      std::vector<PeerId> gone;
      for (PeerId p : peers_)
         if (!members.count(p)) gone.push_back(p);
      for (PeerId p : gone) drop_peer(p, "left the lobby", out);
      for (auto it = kicked_.begin(); it != kicked_.end();) // forget kicks once they are gone
         it = members.count(*it) ? std::next(it) : kicked_.erase(it);
   } else if (state_ == State::Joined) {
      if (!members.count(host_) || g_api.GetLobbyOwner(g_api.mm, lobby_) != host_) {
         out.push_back({TransportEvent::Kind::Disconnected, host_, {}, "the host left the lobby"});
         leave_lobby();
      }
   }
}

void SteamTransport::check_sessions(std::vector<TransportEvent>& out)
{
   std::vector<PeerId> failed;
   for (PeerId p : peers_) {
      steam::P2PSessionState_t s{};
      if (g_api.GetP2PSessionState(g_api.net, p, &s) && s.m_eP2PSessionError != 0) failed.push_back(p);
   }
   for (PeerId p : failed) {
      if (state_ == State::Joined) {
         out.push_back({TransportEvent::Kind::Disconnected, p, {}, "connection to the host failed"});
         leave_lobby();
         return;
      }
      drop_peer(p, "connection failed", out);
   }
}

void SteamTransport::read_packets(std::vector<TransportEvent>& out)
{
   uint32_t size = 0;
   for (int i = 0; i < 4096 && g_api.IsP2PPacketAvailable(g_api.net, &size, steam::kChannel); i++) {
      // Always read the packet (that removes it), then decide whether to keep it.
      std::vector<uint8_t> buf(size ? size : 1);
      uint32_t got = 0;
      uint64_t from = 0;
      if (!g_api.ReadP2PPacket(g_api.net, buf.data(), (uint32_t)buf.size(), &got, &from, steam::kChannel)) break;
      if (!peers_.count(from)) {
         if (!logged_stranger_) {
            logged_stranger_ = true;
            log_line("Steam: ignoring packets from %llu: not a player in this lobby", (unsigned long long)from);
         }
         continue;
      }
      if (got > wire::kMaxMessage) {
         drop_peer(from, "sent a packet over the size limit", out);
         continue;
      }
      buf.resize(got);
      out.push_back({TransportEvent::Kind::Message, from, std::move(buf), {}});
   }
}

void SteamTransport::poll(std::vector<TransportEvent>& out)
{
   for (auto& e : pending_) out.push_back(std::move(e));
   pending_.clear();
   if (!g_api.loaded || state_ == State::Idle) return;

   bool failed = false;
   if (state_ == State::Creating && g_api.IsAPICallCompleted(g_api.utils, call_, &failed)) {
      steam::LobbyCreated_t r{};
      const bool got = g_api.GetAPICallResult(g_api.utils, call_, &r, sizeof(r), steam::k_iLobbyCreated, &failed);
      call_ = 0;
      if (!got || failed || r.m_eResult != steam::k_EResultOK) {
         log_line("Steam: lobby creation result: read %d, failed %d, result %d", got, failed, r.m_eResult);
         fail("could not create a lobby");
         return;
      }
      lobby_ = r.m_ulSteamIDLobby;
      g_api.SetLobbyData(g_api.mm, lobby_, "gct_protocol", std::to_string(GCT_PROTOCOL_VERSION).c_str());
      g_api.SetLobbyData(g_api.mm, lobby_, "gct_version", GCT_VERSION);
      state_ = State::Hosting;
      log_line("Steam: hosting friends-only lobby %llu (up to %d players)", (unsigned long long)lobby_, max_players_);
   }

   if (state_ == State::Joining && g_api.IsAPICallCompleted(g_api.utils, call_, &failed)) {
      steam::LobbyEnter_t r{};
      const bool got = g_api.GetAPICallResult(g_api.utils, call_, &r, sizeof(r), steam::k_iLobbyEnter, &failed);
      call_ = 0;
      if (!got || failed || r.m_EChatRoomEnterResponse != steam::k_EChatRoomEnterResponseSuccess) {
         log_line("Steam: lobby join result: read %d, failed %d, response %u", got, failed,
                  r.m_EChatRoomEnterResponse);
         fail("could not join the lobby (full, closed, or not a friend's)");
         return;
      }
      lobby_ = r.m_ulSteamIDLobby;
      const char* protocol = g_api.GetLobbyData(g_api.mm, lobby_, "gct_protocol");
      if (!protocol || std::to_string(GCT_PROTOCOL_VERSION) != protocol) {
         fail("that lobby is not an Online Galactic Conquest lobby of this version");
         return;
      }
      host_ = g_api.GetLobbyOwner(g_api.mm, lobby_);
      if (!host_ || host_ == self_) {
         fail("the lobby has no host");
         return;
      }
      peers_.insert(host_);
      g_api.AcceptP2PSessionWithUser(g_api.net, host_);
      state_ = State::Joined;
      log_line("Steam: in lobby %llu, host %llu", (unsigned long long)lobby_, (unsigned long long)host_);
      out.push_back({TransportEvent::Kind::Connected, host_, {}, {}});
   }

   if (state_ == State::Hosting || state_ == State::Joined) {
      const uint64_t t = now_us();
      if (t >= next_sync_us_) {
         next_sync_us_ = t + 500 * 1000; // twice a second
         sync_members(out);
         if (state_ != State::Idle) check_sessions(out);
      }
      if (state_ != State::Idle) read_packets(out);
   }
}
