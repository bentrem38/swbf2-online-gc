-- Online Galactic Conquest: mission script.
--
-- Runs in each battle's Lua environment, once, on the first frame after the
-- battle has loaded.
--
-- Functions from the mod: GCT_Log(text), GCT_Version(), GCT_Ping(),
-- GCT_NetHost(), GCT_NetJoin(address), GCT_NetLeave(), GCT_NetSend(peer, text),
-- GCT_NetIsHost().

GCT_Log("mission.lua: mod " .. GCT_Version() .. ", ping -> " .. GCT_Ping())
