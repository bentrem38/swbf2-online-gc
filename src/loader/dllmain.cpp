// dsound.dll proxy loader.
//
// BattlefrontII.exe imports dsound.dll, and Process Monitor shows the game
// looking for it in GameData before System32, so this file is loaded
// automatically at game start. (winmm.dll was tried first and does not work:
// Windows loads it from System32 before the game's imports are processed.)
//
// It does two things:
//   1. Loads the real dsound.dll and forwards every export to it (the stubs in
//      proxy_stubs.inc), so the game and Windows never notice the swap.
//   2. Loads the mod itself, gct\gct.dll, and calls GCT_Init.
//
// Compatibility: if another mod also needs to be dsound.dll (for example
// DSOAL), rename that file to dsound_<anything>.dll and it is loaded in place
// of the system copy, the same chain-loading convention BF2GameExt uses for
// dinput8.dll.
//
// Keep this file small. All mod logic belongs in gct.dll.

#include <windows.h>

#include "proxy_stubs.inc"

using PFN_GCT_Init = BOOL(__cdecl*)(uintptr_t exe_base, const char* gct_dir);
using PFN_GCT_Shutdown = void(__cdecl*)();

static HMODULE g_real_dll = nullptr;
static HMODULE g_gct = nullptr;
static PFN_GCT_Shutdown g_gct_shutdown = nullptr;

// Directory this DLL lives in (the game's GameData folder), with a trailing slash.
static void GetOwnDir(HMODULE self, char* out, DWORD size)
{
   GetModuleFileNameA(self, out, size);
   char* slash = strrchr(out, '\\');
   if (slash) slash[1] = '\0';
}

static bool LoadRealDll(const char* own_dir)
{
   // 1. A chained proxy from another mod, renamed to dsound_*.dll.
   char pattern[MAX_PATH];
   wsprintfA(pattern, "%s" PROXY_DLL_NAME "_*.dll", own_dir);
   WIN32_FIND_DATAA fd;
   HANDLE find = FindFirstFileA(pattern, &fd);
   if (find != INVALID_HANDLE_VALUE) {
      char chain_path[MAX_PATH];
      wsprintfA(chain_path, "%s%s", own_dir, fd.cFileName);
      g_real_dll = LoadLibraryA(chain_path);
      FindClose(find);
   }

   // 2. Otherwise the system copy. On 64-bit Windows a 32-bit process asking
   //    for System32 is redirected to SysWOW64, which is the right one.
   if (!g_real_dll) {
      char sys_dir[MAX_PATH];
      GetSystemDirectoryA(sys_dir, MAX_PATH);
      char real_path[MAX_PATH];
      wsprintfA(real_path, "%s\\" PROXY_DLL_NAME ".dll", sys_dir);
      g_real_dll = LoadLibraryA(real_path);
   }

   if (!g_real_dll) return false;

   for (unsigned i = 0; i < kExportCount; i++) {
      g_real[i] = kExportNames[i]
         ? GetProcAddress(g_real_dll, kExportNames[i])
         : GetProcAddress(g_real_dll, MAKEINTRESOURCEA(kExportOrdinals[i]));
   }
   return true;
}

static void LoadMod(const char* own_dir)
{
   char gct_dir[MAX_PATH];
   wsprintfA(gct_dir, "%sgct\\", own_dir);

   // gct\gct.ini: [General] Enabled=0 turns the whole mod off.
   char ini_path[MAX_PATH];
   wsprintfA(ini_path, "%sgct.ini", gct_dir);
   if (!GetPrivateProfileIntA("General", "Enabled", 1, ini_path)) return;

   char dll_path[MAX_PATH];
   wsprintfA(dll_path, "%sgct.dll", gct_dir);
   g_gct = LoadLibraryA(dll_path);
   if (!g_gct) return;  // Not installed: behave as a plain dsound.dll.

   auto init = (PFN_GCT_Init)GetProcAddress(g_gct, "GCT_Init");
   g_gct_shutdown = (PFN_GCT_Shutdown)GetProcAddress(g_gct, "GCT_Shutdown");
   if (init) init((uintptr_t)GetModuleHandleW(nullptr), gct_dir);
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved)
{
   switch (reason) {
   case DLL_PROCESS_ATTACH: {
      DisableThreadLibraryCalls(module);
      char own_dir[MAX_PATH];
      GetOwnDir(module, own_dir, MAX_PATH);
      if (!LoadRealDll(own_dir)) return FALSE;  // Without it nothing works.
      LoadMod(own_dir);
   } break;

   case DLL_PROCESS_DETACH:
      if (g_gct_shutdown) g_gct_shutdown();
      // When the whole process is exiting (reserved != null), Windows frees
      // everything itself and calling FreeLibrary here is unsafe.
      if (!reserved) {
         if (g_gct) FreeLibrary(g_gct);
         if (g_real_dll) FreeLibrary(g_real_dll);
      }
      break;
   }
   return TRUE;
}
