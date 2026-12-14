-- Online Galactic Conquest: shell script.
--
-- Runs in the shell Lua environment (main menu and Galactic Conquest map),
-- once each time that environment opens: at game start and after every
-- battle. It runs after the game has loaded all of its own menu scripts, so
-- stock screens such as ifs_freeform_main already exist here.
--
-- Functions from the mod: GCT_Log(text), GCT_Version(), GCT_Ping(),
-- GCT_NetHost(), GCT_NetJoin(address), GCT_NetLeave(), GCT_NetSend(peer, text),
-- GCT_NetIsHost().

GCT_Log("shell.lua: mod " .. GCT_Version() .. ", ping -> " .. GCT_Ping())

-- Network events from the mod: kind is "joined", "left" or "text"; peer is
-- the player's ID as a string. Phase 4 test: a joining player says hello,
-- and the host echoes every text back (only the host, so it never loops).
function gct_on_net_event(kind, peer, text)
   GCT_Log("net " .. kind .. " from peer " .. peer .. ": " .. text)
   if kind == "joined" and not GCT_NetIsHost() then
      GCT_NetSend(peer, "hello from a player")
   elseif kind == "text" and GCT_NetIsHost() then
      GCT_NetSend(peer, "echo: " .. text)
   end
end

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

   GCT_Log("applying the host's galaxy: turn " .. tostring(state[14]) .. ", team " .. tostring(team))
   ScriptCB_SaveMetagameState(unpack(state))
   SetState("shell")
end
