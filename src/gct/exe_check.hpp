#pragma once

#include <string>

struct ExeIdentity {
   bool read_ok = false;       // The .exe file could be read and parsed.
   std::string file_sha256;    // Hash of the whole file.
   std::string text_sha256;    // Hash of the code (.text) section only.
   bool recognized = false;    // Matches a build this mod supports.
   const char* build_name = "unknown";
};

// Reads the game's .exe from disk (not memory, so other mods' in-memory
// patches cannot change the result) and identifies it.
ExeIdentity identify_exe(const char* exe_path);
