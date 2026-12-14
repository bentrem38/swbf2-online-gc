#pragma once

#include <cstddef>
#include <cstdint>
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

// True if `len` bytes (at most 64) at the unrelocated address `unrelocated_va`
// are the same in memory as in the .exe file on disk, after applying the
// .exe's relocations. False means another program already changed them.
// Only works after identify_exe recognized the .exe.
bool exe_code_matches_disk(uintptr_t exe_base, uintptr_t unrelocated_va, size_t len);

// Frees the copy of the .exe kept for exe_code_matches_disk.
void exe_release_file();
