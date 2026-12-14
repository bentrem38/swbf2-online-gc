#pragma once

#include <cstdint>

// Installs every hook the mod uses. Each hook is checked on its own; one that
// fails its check is skipped and logged, and the rest still install.
//
// Called from GCT_Init (inside DllMain). It only reads and patches memory; it
// never calls game code.
void hooks_install(uintptr_t exe_base, const char* ini_path);
