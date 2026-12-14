#pragma once

// Plain-text log at GameData\gct\gct.log, rewritten every launch.
// Safe to call from DllMain: it only uses the C runtime, never game code.

void log_open(const char* path);
void log_close();
void log_line(const char* fmt, ...);
