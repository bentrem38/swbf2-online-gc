// gct.dll: the mod itself. Loaded by the dsound.dll proxy, which calls GCT_Init.
//
// GCT_Init runs inside the loader's DllMain, under the Windows loader lock,
// before the game's code is runnable. Rules for anything added here:
//   - never call game functions (they fault on Steam at this point)
//   - never wait on another thread
//   - only set things up (read files, install hooks); real work runs from the
//     hooks in hooks.cpp, on the game's main thread

#include <windows.h>
#include <cstdio>

#include "exe_check.hpp"
#include "hooks.hpp"
#include "lua_bridge.hpp"
#include "gc_sync.hpp"
#include "../net/net.hpp"
#include "log.hpp"
#include "version.hpp"

static bool g_enabled = false;

static bool file_exists(const char* path)
{
   DWORD attrs = GetFileAttributesA(path);
   return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

// Logs which other DLL-based mods are installed, for compatibility reports.
static void log_other_mods(const char* game_dir)
{
   struct Known { const char* file; const char* what; };
   static const Known known[] = {
      {"BF2GameExt.dll", "BF2GameExt"},
      {"dinput8.dll", "dinput8.dll proxy (BF2GameExt or other)"},
      {"d3d9.dll", "d3d9.dll proxy (Shader Patch, ReShade or DXVK)"},
      {"winmm.dll", "winmm.dll (leftover; Windows never loads it from GameData)"},
   };
   for (const Known& k : known) {
      char path[MAX_PATH];
      sprintf_s(path, "%s%s", game_dir, k.file);
      if (file_exists(path)) log_line("Found %s: %s", k.file, k.what);
   }

   char pattern[MAX_PATH];
   sprintf_s(pattern, "%sdsound_*.dll", game_dir);
   WIN32_FIND_DATAA fd;
   HANDLE find = FindFirstFileA(pattern, &fd);
   if (find != INVALID_HANDLE_VALUE) {
      log_line("Found %s: chained in place of the system dsound.dll", fd.cFileName);
      FindClose(find);
   }

   // BF2GameExt may load before or after us, depending on the import order.
   // The first-frame hook checks again once the game is running.
   log_line("BF2GameExt loaded at this moment: %s", GetModuleHandleA("BF2GameExt.dll") ? "yes" : "no");
}

static DWORD WINAPI show_unknown_exe_message(LPVOID)
{
   MessageBoxA(nullptr,
               "Online Galactic Conquest is turned off: this BattlefrontII.exe is not a "
               "version the mod supports.\n\nThe rest of the game runs normally. See "
               "GameData\\gct\\gct.log for details.",
               "Online Galactic Conquest", MB_OK | MB_ICONWARNING);
   return 0;
}

extern "C" __declspec(dllexport) BOOL __cdecl GCT_Init(uintptr_t exe_base, const char* gct_dir)
{
   char log_path[MAX_PATH];
   sprintf_s(log_path, "%sgct.log", gct_dir);
   log_open(log_path);
   log_line("Online Galactic Conquest %s (protocol %d), built %s %s", GCT_VERSION,
            GCT_PROTOCOL_VERSION, __DATE__, __TIME__);

   char exe_path[MAX_PATH];
   GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
   log_line("Game executable: %s", exe_path);
   log_line("Executable loaded at 0x%08X", (unsigned)exe_base);

   // GameData folder = the folder above gct\.
   char game_dir[MAX_PATH];
   strcpy_s(game_dir, exe_path);
   char* slash = strrchr(game_dir, '\\');
   if (slash) slash[1] = '\0';
   log_other_mods(game_dir);

   ExeIdentity id = identify_exe(exe_path);
   if (!id.read_ok) {
      log_line("Could not read the executable from disk. Mod disabled.");
   } else {
      log_line("Executable SHA-256: %s", id.file_sha256.c_str());
      log_line("Code section (.text) SHA-256: %s", id.text_sha256.c_str());
      log_line("Identified as: %s", id.build_name);
   }

   g_enabled = id.recognized;

   // For testing the unknown-exe path without swapping executables:
   // gct\gct.ini, [Debug] ForceUnknownExe=1
   char ini_path[MAX_PATH];
   sprintf_s(ini_path, "%sgct.ini", gct_dir);
   if (GetPrivateProfileIntA("Debug", "ForceUnknownExe", 0, ini_path)) {
      log_line("Debug: ForceUnknownExe=1 in gct.ini, treating the executable as unknown.");
      g_enabled = false;
   }
   if (g_enabled) {
      log_line("Executable recognized. Mod enabled.");
      NetSettings net;
      char backend[32];
      GetPrivateProfileStringA("Net", "Backend", "steam", backend, sizeof(backend), ini_path);
      net.backend = backend;
      net.local_port = (uint16_t)GetPrivateProfileIntA("Net", "LocalPort", 47100, ini_path);
      net.max_players = (int)GetPrivateProfileIntA("Net", "MaxPlayers", 4, ini_path);
      if (net.max_players < 2) net.max_players = 2;
      if (net.max_players > 16) net.max_players = 16;
      net_configure(net);
      lua_bridge_init(gct_dir, ini_path);
      gc_sync_init();
      hooks_install(exe_base, ini_path);
   } else {
      log_line("Executable not recognized. Mod disabled; the game runs normally.");
      // A message box cannot be shown under the loader lock, so use a thread.
      HANDLE t = CreateThread(nullptr, 0, show_unknown_exe_message, nullptr, 0, nullptr);
      if (t) CloseHandle(t);
   }
   exe_release_file();
   return TRUE;
}

extern "C" __declspec(dllexport) void __cdecl GCT_Shutdown()
{
   log_line("Shutting down.");
   log_close();
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
   if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(module);
   return TRUE;
}
