-- Online Galactic Conquest: shell script.
--
-- Runs in the shell Lua environment (main menu and Galactic Conquest map),
-- once each time that environment opens: at game start and after every
-- battle. It runs after the game has loaded all of its own menu scripts, so
-- stock screens such as ifs_freeform_main already exist here.
--
-- Functions from the mod: GCT_Log(text), GCT_Version(), GCT_Ping(),
-- GCT_NetHost(), GCT_NetJoin(address), GCT_NetLeave(), GCT_NetSend(peer, text),
-- GCT_NetIsHost(), GCT_NetSelf(), GCT_NetName(id), GCT_GcSend(target, table),
-- GCT_KeepSet(name, value), GCT_KeepGet(name).
--
-- This is Lua 5.0: no # operator (use table.getn), varargs come in `arg`.

GCT_Log("shell.lua: mod " .. GCT_Version() .. ", ping -> " .. GCT_Ping())

-- Phase 5b: a player loads the host's galaxy. `state` holds the 26 values the
-- host's ifs_freeform_main:SaveState passed to ScriptCB_SaveMetagameState,
-- as {[1] = ..., [26] = ..., n = 26}. Storing them with the game's own save
-- function and restarting the shell makes the game open Galactic Conquest
-- from them, the same way it does after loading a saved campaign.
function gct_apply_galaxy(state)
   -- Value 3 maps local profile names to teams. This player's profile is not
   -- in the host's table, so put it on the host's team (co-op).
   local team = state[13]
   if state[3] then
      for _, t in pairs(state[3]) do
         team = t
         break
      end
   end
   local controller = (ScriptCB_GetPrimaryController() or 0) + 1
   local me = ScriptCB_ununicode(ScriptCB_GetProfileName(controller))
   state[3] = {}
   state[3][me] = team or 1

   -- Value 15 is the screen to reopen. Open the galaxy map instead of, say,
   -- the host's battle screens; battles are Phase 6.
   state[15] = nil
   -- Live updates restart from this galaxy.
   GCT_KeepSet("delta_seq", nil)

   GCT_Log("applying the host's galaxy: turn " .. tostring(state[14]) .. ", team " .. tostring(team))
   ScriptCB_SaveMetagameState(unpack(state))
   SetState("shell")
end

-- ===========================================================================
-- Phase 5c: online turns
--
-- The host owns the turn order. Players sit in seats (the host first, then
-- in join order).
--
-- Co-op: everyone is on the human faction, and the team leader (the host)
-- makes all of that faction's galaxy moves. Teammates do not get galaxy
-- turns; they watch, and join the battles (Phase 6). The AI's turns run on
-- the host only, and the host also answers the AI's attacks (picking the
-- defence on the battle screens).
-- Versus (Phase 5e): each team's leader plays that team's turns.
--
-- The host sends {kind = "turn", ...} to everyone whenever the turn changes.
-- Only the "actor" can use the Galactic Conquest screens; everyone else is
-- locked and sees whose turn it is. A player who is the actor ends their
-- turn by asking the host ({kind = "end_turn"}).
--
-- The turn state is kept in the mod (GCT_KeepSet) because the shell's Lua
-- state is wiped after every battle and every galaxy load.
-- ===========================================================================

local function turn_state()
   return GCT_KeepGet("turn")
end

-- True when this machine is in an online campaign.
function gct_online()
   return GCT_NetIsHost() or turn_state() ~= nil
end

-- True when this machine may use the Galactic Conquest screens right now.
function gct_may_act()
   local t = turn_state()
   if not t then
      return true -- offline play: the game as normal
   end
   if gct_waiting_for_host then
      return false
   end
   if t.actor == "" then
      -- AI turn: the AI plays on the host, and the host answers its attacks.
      return GCT_NetIsHost()
   end
   return t.actor == GCT_NetSelf()
end

-- ---- Host side ----------------------------------------------------------------

local function host_seats()
   local s = GCT_KeepGet("seats")
   if not s then
      s = { GCT_NetSelf() }
   end
   return s
end

local function names_for(seats)
   local names = {}
   for i = 1, table.getn(seats) do
      names[seats[i]] = GCT_NetName(seats[i])
   end
   return names
end

local function broadcast_turn(t)
   GCT_KeepSet("turn", t)
   GCT_GcSend("all", t)
   GCT_Log("turn " .. tostring(t.turn) .. ": team " .. tostring(t.team) .. ", " ..
           (t.actor == "" and "AI" or GCT_NetName(t.actor)))
end

-- Sends a fresh galaxy snapshot (ifs_freeform_main:SaveState is captured by the mod).
local function send_galaxy()
   if ScriptCB_IsScreenInStack("ifs_freeform_main") then
      ifs_freeform_main:SaveState()
   end
end

-- Works out who acts on turn `turn_no`, which is about to start for `team`.
-- Co-op: the human faction's leader is the host (seat 1); "" means the AI.
local function next_turn_state(turn_no, team, human)
   local seats = host_seats()
   return {
      kind = "turn",
      turn = turn_no,
      team = team,
      actor = human and seats[1] or "",
      seats = seats,
      names = names_for(seats),
   }
end

local function host_player_joined(id)
   local seats = host_seats()
   for i = 1, table.getn(seats) do
      if seats[i] == id then
         return
      end
   end
   table.insert(seats, id)
   GCT_KeepSet("seats", seats)
   local t = turn_state()
   if t then
      t.seats = seats
      t.names = names_for(seats)
      broadcast_turn(t)
      send_galaxy()
   end
end

local function host_player_left(id)
   local seats = host_seats()
   local kept = {}
   for i = 1, table.getn(seats) do
      if seats[i] ~= id then
         table.insert(kept, seats[i])
      end
   end
   GCT_KeepSet("seats", kept)
   local t = turn_state()
   if t then
      t.seats = kept
      t.names = names_for(kept)
      if t.actor == id then
         t.actor = GCT_NetSelf() -- the host takes the turn (full rules in 5e)
      end
      broadcast_turn(t)
   end
end

-- ---- Live galaxy updates (Phase 5d) ---------------------------------------------
-- The 26 shared values, in the order ifs_freeform_main:SaveState saves them.
-- 3 (local profile names) and 15 (screen to reopen) belong to each machine,
-- so they are left out of syncing and checksums.

function gct_shared_state()
   local m = ifs_freeform_main
   local f = ifs_freeform_fleet or {}
   return {
      m.custom, m.scenario, nil, m.lastSelected, m.lastFleet, m.planetTeam, m.planetFleet,
      m.planetNext, m.teamResources, ifs_purchase_unit_owned, ifs_purchase_tech_cards,
      ifs_purchase_tech_using, m.playerTeam, m.turnNumber, nil, f.turnNumber, f.planetStart,
      f.planetNext, m.launchMission, m.activeBonus, m.winnerTeam, m.fleetBattle,
      m.recentPlanets, m.planetResources, m.battleResources, m.soakMode,
      n = 26,
   }
end

-- Where each shared value lives. nil entries are the per-machine values.
local value_setters = {
   function(v) ifs_freeform_main.custom = v end,
   function(v) ifs_freeform_main.scenario = v end,
   nil,
   function(v) ifs_freeform_main.lastSelected = v end,
   function(v) ifs_freeform_main.lastFleet = v end,
   function(v) ifs_freeform_main.planetTeam = v end,
   function(v) ifs_freeform_main.planetFleet = v end,
   function(v) ifs_freeform_main.planetNext = v end,
   function(v) ifs_freeform_main.teamResources = v end,
   function(v) ifs_purchase_unit_owned = v end,
   function(v) ifs_purchase_tech_cards = v end,
   function(v) ifs_purchase_tech_using = v end,
   function(v) ifs_freeform_main.playerTeam = v end,
   function(v) ifs_freeform_main.turnNumber = v end,
   nil,
   function(v) if ifs_freeform_fleet then ifs_freeform_fleet.turnNumber = v end end,
   function(v) if ifs_freeform_fleet then ifs_freeform_fleet.planetStart = v end end,
   function(v) if ifs_freeform_fleet then ifs_freeform_fleet.planetNext = v end end,
   function(v) ifs_freeform_main.launchMission = v end,
   function(v) ifs_freeform_main.activeBonus = v end,
   function(v) ifs_freeform_main.winnerTeam = v end,
   function(v) ifs_freeform_main.fleetBattle = v end,
   function(v) ifs_freeform_main.recentPlanets = v end,
   function(v) ifs_freeform_main.planetResources = v end,
   function(v) ifs_freeform_main.battleResources = v end,
   function(v) ifs_freeform_main.soakMode = v end,
}

-- Rebuilds the fleet models from planetFleet, the way ifs_freeform_main.Enter
-- places them. (Planet colours are redrawn every frame from planetTeam.)
function gct_rebuild_fleets()
   local m = ifs_freeform_main
   if not (m.fleetPtr and m.modelMatrix and m.fleetClass and m.planetFleet) then
      return
   end
   for _, ptrs in pairs(m.fleetPtr) do
      for _, entity in pairs(ptrs) do
         DeleteEntity(entity)
      end
   end
   m.fleetPtr = { {}, {} }
   for planet, team in pairs(m.planetFleet) do
      local matrices = m.modelMatrix[planet]
      if matrices then
         if team == 0 then
            m.fleetPtr[1][planet] = CreateEntity(m.fleetClass[1], matrices[1])
            m.fleetPtr[2][planet] = CreateEntity(m.fleetClass[2], matrices[2])
         elseif team == 1 or team == 2 then
            m.fleetPtr[team][planet] = CreateEntity(m.fleetClass[team], matrices[team])
         end
      end
   end
end

-- Shows the current turn and credits on whichever GC screen is open.
function gct_refresh_player_text()
   local screens = { ifs_freeform_fleet, ifs_freeform_purchase_unit, ifs_freeform_purchase_tech,
                     ifs_freeform_battle_mode, ifs_freeform_battle_card }
   for i = 1, table.getn(screens) do
      local sc = screens[i]
      if sc and sc.player then
         ifs_freeform_main:UpdatePlayerText(sc.player)
      end
   end
end

local last_resync_request = -100

local function request_resync(why)
   local now = ScriptCB_GetMissionTime and ScriptCB_GetMissionTime() or 0
   if now - last_resync_request < 5 then
      return -- one request is enough; the galaxy is on its way
   end
   last_resync_request = now
   GCT_Log("galaxy out of step (" .. why .. "), asking the host for the whole galaxy")
   local t = turn_state()
   if t and t.seats and t.seats[1] then
      GCT_GcSend(t.seats[1], { kind = "resync" })
   end
end

-- Player: applies one live update from the host.
function gct_apply_delta(m)
   if type(m.seq) ~= "number" or type(m.values) ~= "table" or type(m.sum) ~= "string" then
      GCT_Log("ignored a malformed galaxy update")
      return
   end
   if not ScriptCB_IsScreenInStack("ifs_freeform_main") then
      return -- not on the galaxy map yet; the galaxy load brings us up to date
   end
   local last = GCT_KeepGet("delta_seq")
   if last and m.seq ~= last + 1 then
      request_resync("update " .. m.seq .. " came after " .. last)
      return
   end
   GCT_KeepSet("delta_seq", m.seq)

   local fleets_changed = false
   local turn_changed = m.values[13] ~= nil and m.values[13] ~= ifs_freeform_main.playerTeam
   for i, v in pairs(m.values) do
      local set = type(i) == "number" and value_setters[i]
      if set then
         set(v)
         if i == 7 then
            fleets_changed = true
         end
      end
   end
   if type(m.cleared) == "table" then
      for i, _ in pairs(m.cleared) do
         local set = type(i) == "number" and value_setters[i]
         if set then
            set(nil)
            if i == 7 then
               fleets_changed = true
            end
         end
      end
   end
   if fleets_changed then
      gct_rebuild_fleets()
   end
   if turn_changed then
      -- The same screen change the host's NextTurn makes: back to the map,
      -- then the human team's screen or the AI's (which only watches here).
      ifs_freeform_main:SetActiveTeam(ifs_freeform_main.playerTeam)
      ScriptCB_PopScreen("ifs_freeform_main")
      if ifs_freeform_main.joystick then
         ScriptCB_PushScreen("ifs_freeform_fleet")
      else
         ScriptCB_PushScreen("ifs_freeform_ai")
      end
   end
   gct_refresh_player_text()

   local mine = GCT_GcChecksum(gct_shared_state())
   if mine ~= m.sum then
      request_resync("checksum " .. tostring(mine) .. " instead of " .. m.sum)
   end
end

-- Called by the mod about 10 times a second while in the shell.
function gct_on_frame()
   if GCT_NetIsHost() and ScriptCB_IsScreenInStack("ifs_freeform_main") then
      GCT_GcSyncState(gct_shared_state())
   end
end

-- ---- Messages -------------------------------------------------------------------

-- Cleans text from the network before it is shown: printable ASCII, 20 chars.
local function clean_name(s)
   if type(s) ~= "string" then
      return "Player"
   end
   s = string.gsub(s, "[^%w%s%p]", "?")
   return string.sub(s, 1, 20)
end

-- Checks a turn message from the host. Everything from the network is data
-- that might be wrong; anything odd rejects the whole message.
local function valid_turn(m)
   if type(m.turn) ~= "number" or (m.team ~= 1 and m.team ~= 2) or type(m.actor) ~= "string" or
      type(m.seats) ~= "table" or type(m.names) ~= "table" then
      return false
   end
   local n = table.getn(m.seats)
   if n < 1 or n > 16 then
      return false
   end
   for i = 1, n do
      if type(m.seats[i]) ~= "string" then
         return false
      end
   end
   for id, name in pairs(m.names) do
      m.names[id] = clean_name(name)
   end
   return true
end

function gct_on_gc_message(from, m)
   if GCT_NetIsHost() then
      if m.kind == "end_turn" then
         local t = turn_state()
         if not t or t.actor ~= from then
            GCT_Log("rejected end_turn from " .. GCT_NetName(from) .. ": not their turn")
            return
         end
         if not ScriptCB_IsScreenInStack("ifs_freeform_main") then
            GCT_Log("rejected end_turn: the host is not on the galaxy map")
            return
         end
         GCT_Log(GCT_NetName(from) .. " ended their turn")
         ifs_freeform_main:NextTurn()
      elseif m.kind == "resync" then
         GCT_Log(GCT_NetName(from) .. " asked for the whole galaxy again")
         send_galaxy()
      else
         GCT_Log("ignored message \"" .. tostring(m.kind) .. "\" from a player")
      end
      return
   end

   -- Player side: only the host sends these (the mod accepts nothing else).
   if m.kind == "delta" then
      gct_apply_delta(m)
   elseif m.kind == "turn" then
      if not valid_turn(m) then
         GCT_Log("ignored a malformed turn message from the host")
         return
      end
      gct_waiting_for_host = nil
      GCT_KeepSet("turn", m)
      gct_refresh_player_text()
      GCT_Log("turn " .. m.turn .. ": " .. (m.actor == "" and "AI" or
              (m.actor == GCT_NetSelf() and "your turn" or (m.names[m.actor] or "?") .. "'s turn")))
   end
end

function gct_on_net_event(kind, peer, text)
   GCT_Log("net " .. kind .. " from peer " .. peer .. ": " .. text)
   if GCT_NetIsHost() then
      if kind == "joined" then
         host_player_joined(peer)
      elseif kind == "left" then
         host_player_left(peer)
      end
   elseif kind == "left" then
      GCT_KeepSet("turn", nil) -- the host is gone; play goes back to normal
      gct_waiting_for_host = nil
   end
end

-- ---- Wrapping the stock screens ----------------------------------------------
-- Wrapping keeps every stock function; ours only runs around it.

local function wrap(owner, name, make)
   local original = owner and owner[name]
   if type(original) == "function" then
      owner[name] = make(original)
   end
end

-- Lock every input handler of the GC screens except Input_Start (the pause
-- menu) and mouse movement (hover and edge scrolling only look around).
local locked_screens = {
   "ifs_freeform_fleet", "ifs_freeform_purchase_unit", "ifs_freeform_purchase_tech",
   "ifs_freeform_battle", "ifs_freeform_battle_mode", "ifs_freeform_battle_card",
   "ifs_freeform_result", "ifs_freeform_summary", "ifs_freeform_focus",
   "ifs_freeform_cheat", "ifs_freeform_end", "ifs_freeform_ai",
}
for i = 1, table.getn(locked_screens) do
   local screen = _G[locked_screens[i]]
   if screen then
      local names = {}
      for name, f in pairs(screen) do
         if type(f) == "function" and string.sub(name, 1, 6) == "Input_" and name ~= "Input_Start" then
            table.insert(names, name)
         end
      end
      for j = 1, table.getn(names) do
         wrap(screen, names[j], function(original)
            return function(a, b, c, d)
               if not gct_may_act() then
                  return
               end
               return original(a, b, c, d)
            end
         end)
      end
   end
end

-- The pause menu: online players other than the host cannot load or cheat.
wrap(ifs_freeform_menu, "Input_Accept", function(original)
   return function(self, a, b)
      if turn_state() and not GCT_NetIsHost() and (self.CurButton == "load" or self.CurButton == "cheat") then
         return
      end
      return original(self, a, b)
   end
end)

-- The AI's turn runs only on the host. Players just watch.
wrap(ifs_freeform_ai, "Enter", function(original)
   return function(self, a, b)
      if turn_state() and not GCT_NetIsHost() then
         self.Update = function() end
         return
      end
      return original(self, a, b)
   end
end)

-- Show whose turn it is in the player text of every GC screen.
wrap(ifs_freeform_main, "UpdatePlayerText", function(original)
   return function(self, elem)
      original(self, elem)
      local t = turn_state()
      if t and t.actor ~= "" and elem and elem.name then
         local text
         if t.actor == GCT_NetSelf() and not gct_waiting_for_host then
            text = "Your turn"
         else
            text = clean_name(t.names and t.names[t.actor]) .. "'s turn"
         end
         IFText_fnSetUString(elem.name, ScriptCB_tounicode(text))
      end
   end
end)

-- Ending a turn: the host does it for real and tells everyone; a player asks
-- the host.
wrap(ifs_freeform_main, "NextTurn", function(original)
   return function(self)
      if not gct_online() then
         return original(self)
      end
      if not GCT_NetIsHost() then
         if gct_may_act() then
            gct_waiting_for_host = true
            local t = turn_state()
            GCT_GcSend(t.seats[1], { kind = "end_turn" })
            GCT_Log("asked the host to end the turn")
         end
         return
      end
      -- Host: the next team and whether a human plays it, before the screens change.
      local team = 3 - self.playerTeam
      local human = self.teamController and self.teamController[team] ~= nil
      local t = next_turn_state((self.turnNumber or 0) + 1, team, human)
      GCT_KeepSet("turn", t)
      original(self)
      broadcast_turn(t) -- the galaxy itself follows as live updates
   end
end)

-- The host starts the turn order when Galactic Conquest opens, and sends the
-- galaxy every time it opens (for example after a battle).
wrap(ifs_freeform_main, "Enter", function(original)
   return function(self, bFwd)
      original(self, bFwd)
      if not bFwd or not GCT_NetIsHost() then
         return
      end
      local t = turn_state()
      if not t then
         local human = self.teamController and self.teamController[self.playerTeam] ~= nil
         t = next_turn_state(self.turnNumber or 1, self.playerTeam, human)
      end
      broadcast_turn(t)
      send_galaxy()
   end
end)
