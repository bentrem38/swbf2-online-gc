#include "log.hpp"

#include <windows.h>
#include <cstdarg>
#include <cstdio>

static FILE* g_log = nullptr;
static CRITICAL_SECTION g_lock;
static bool g_lock_ready = false;

void log_open(const char* path)
{
   if (!g_lock_ready) {
      InitializeCriticalSection(&g_lock);
      g_lock_ready = true;
   }
   if (fopen_s(&g_log, path, "w") != 0) g_log = nullptr;
}

void log_close()
{
   if (!g_lock_ready) return;
   EnterCriticalSection(&g_lock);
   if (g_log) {
      fclose(g_log);
      g_log = nullptr;
   }
   LeaveCriticalSection(&g_lock);
}

void log_line(const char* fmt, ...)
{
   if (!g_lock_ready || !g_log) return;

   SYSTEMTIME t;
   GetLocalTime(&t);

   EnterCriticalSection(&g_lock);
   fprintf(g_log, "[%02u:%02u:%02u.%03u] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
   va_list args;
   va_start(args, fmt);
   vfprintf(g_log, fmt, args);  // fmt is always a literal in our code, never peer text.
   va_end(args);
   fputc('\n', g_log);
   fflush(g_log);
   LeaveCriticalSection(&g_lock);
}
