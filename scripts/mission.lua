-- Online Galactic Conquest: mission script.
--
-- Runs in each battle's Lua environment, once, on the first frame after the
-- battle has loaded.
--
-- Functions from the mod: GCT_Log(text), GCT_Version(), GCT_Ping().

GCT_Log("mission.lua: mod " .. GCT_Version() .. ", ping -> " .. GCT_Ping())
