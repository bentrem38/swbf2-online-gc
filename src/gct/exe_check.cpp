#include "exe_check.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

// Supported builds.
//
// kSteamFileSha256 is the canonical Steam BattlefrontII.exe (matches the
// SWBF2 Memory Map and BF2GameExt). A clean install passes on this alone.
//
// kKnownTextSha256 lists code-section hashes. The first launch logs the
// .text hash; copy it in here so header-only patches such as the 4GB patch,
// which change the file hash but not the code, are still recognized.
static const char* const kSteamFileSha256 =
   "3bfdb0931885de776126957aa4883b691fc391b58126ff639e36592309d75e90";

static const char* const kKnownTextSha256[] = {
   // Steam BattlefrontII.exe code section, logged on first launch.
   "0a8dbb5770c303d383272037414380954457fc7ee96411f58583086aef561924",
};

static std::string sha256_hex(const unsigned char* data, size_t size)
{
   BCRYPT_ALG_HANDLE alg = nullptr;
   BCRYPT_HASH_HANDLE hash = nullptr;
   unsigned char digest[32] = {};
   std::string hex;

   if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return hex;
   if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0 &&
       BCryptHashData(hash, (PUCHAR)data, (ULONG)size, 0) == 0 &&
       BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
      char buf[65];
      for (int i = 0; i < 32; i++) sprintf_s(buf + i * 2, 3, "%02x", digest[i]);
      hex.assign(buf, 64);
   }
   if (hash) BCryptDestroyHash(hash);
   BCryptCloseAlgorithmProvider(alg, 0);
   return hex;
}

static bool read_file(const char* path, std::vector<unsigned char>& out)
{
   FILE* f = nullptr;
   if (fopen_s(&f, path, "rb") != 0 || !f) return false;
   fseek(f, 0, SEEK_END);
   long size = ftell(f);
   fseek(f, 0, SEEK_SET);
   if (size <= 0 || size > 64 * 1024 * 1024) {
      fclose(f);
      return false;
   }
   out.resize((size_t)size);
   bool ok = fread(out.data(), 1, out.size(), f) == out.size();
   fclose(f);
   return ok;
}

// Finds the raw bytes of the .text section, with bounds checks on every field.
static bool find_text_section(const std::vector<unsigned char>& file, size_t& offset, size_t& size)
{
   if (file.size() < sizeof(IMAGE_DOS_HEADER)) return false;
   auto dos = (const IMAGE_DOS_HEADER*)file.data();
   if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
   if (dos->e_lfanew < 0 || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > file.size()) return false;

   auto nt = (const IMAGE_NT_HEADERS32*)(file.data() + dos->e_lfanew);
   if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

   size_t sections_at = (size_t)dos->e_lfanew + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) +
                        nt->FileHeader.SizeOfOptionalHeader;
   size_t count = nt->FileHeader.NumberOfSections;
   if (sections_at + count * sizeof(IMAGE_SECTION_HEADER) > file.size()) return false;

   auto sections = (const IMAGE_SECTION_HEADER*)(file.data() + sections_at);
   for (size_t i = 0; i < count; i++) {
      if (memcmp(sections[i].Name, ".text", 6) == 0) {
         offset = sections[i].PointerToRawData;
         size = sections[i].SizeOfRawData;
         return offset + size <= file.size() && size > 0;
      }
   }
   return false;
}

ExeIdentity identify_exe(const char* exe_path)
{
   ExeIdentity id;
   std::vector<unsigned char> file;
   if (!read_file(exe_path, file)) return id;

   id.file_sha256 = sha256_hex(file.data(), file.size());

   size_t text_offset = 0, text_size = 0;
   if (find_text_section(file, text_offset, text_size))
      id.text_sha256 = sha256_hex(file.data() + text_offset, text_size);

   id.read_ok = !id.file_sha256.empty();

   if (id.file_sha256 == kSteamFileSha256) {
      id.recognized = true;
      id.build_name = "Steam (original file)";
   } else if (!id.text_sha256.empty()) {
      for (const char* known : kKnownTextSha256) {
         if (known && id.text_sha256 == known) {
            id.recognized = true;
            id.build_name = "Steam (code matches, header modified)";
            break;
         }
      }
   }
   return id;
}
