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
