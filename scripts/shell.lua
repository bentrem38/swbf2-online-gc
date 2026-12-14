-- Online Galactic Conquest: shell script.
--
-- Runs in the shell Lua environment (main menu and Galactic Conquest map),
-- once each time that environment opens: at game start and after every
-- battle. It runs after the game has loaded all of its own menu scripts, so
-- stock screens such as ifs_freeform_main already exist here.
--
-- Functions from the mod: GCT_Log(text), GCT_Version(), GCT_Ping().

GCT_Log("shell.lua: mod " .. GCT_Version() .. ", ping -> " .. GCT_Ping())
