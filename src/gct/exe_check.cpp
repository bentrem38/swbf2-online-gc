#include "exe_check.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <utility>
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

// A bounds-checked view of the PE headers inside the file bytes.
struct PeView {
   const IMAGE_NT_HEADERS32* nt = nullptr;
   const IMAGE_SECTION_HEADER* sections = nullptr;
   size_t count = 0;
};

static bool parse_pe(const std::vector<unsigned char>& file, PeView& pe)
{
   if (file.size() < sizeof(IMAGE_DOS_HEADER)) return false;
   auto dos = (const IMAGE_DOS_HEADER*)file.data();
   if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
   if (dos->e_lfanew < 0 || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > file.size()) return false;

   auto nt = (const IMAGE_NT_HEADERS32*)(file.data() + dos->e_lfanew);
   if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
   if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return false;

   size_t sections_at = (size_t)dos->e_lfanew + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) +
                        nt->FileHeader.SizeOfOptionalHeader;
   size_t count = nt->FileHeader.NumberOfSections;
   if (sections_at + count * sizeof(IMAGE_SECTION_HEADER) > file.size()) return false;

   pe.nt = nt;
   pe.sections = (const IMAGE_SECTION_HEADER*)(file.data() + sections_at);
   pe.count = count;
   return true;
}

// Finds the raw bytes of the .text section.
static bool find_text_section(const std::vector<unsigned char>& file, size_t& offset, size_t& size)
{
   PeView pe;
   if (!parse_pe(file, pe)) return false;
   for (size_t i = 0; i < pe.count; i++) {
      if (memcmp(pe.sections[i].Name, ".text", 6) == 0) {
         offset = pe.sections[i].PointerToRawData;
         size = pe.sections[i].SizeOfRawData;
         return offset + size <= file.size() && size > 0;
      }
   }
   return false;
}

// Converts an RVA range to a file offset, if the whole range is stored in the file.
static bool rva_to_offset(const std::vector<unsigned char>& file, const PeView& pe, uint32_t rva,
                          size_t len, size_t& offset)
{
   for (size_t i = 0; i < pe.count; i++) {
      const IMAGE_SECTION_HEADER& s = pe.sections[i];
      if (rva >= s.VirtualAddress && (size_t)(rva - s.VirtualAddress) + len <= s.SizeOfRawData) {
         offset = (size_t)s.PointerToRawData + (rva - s.VirtualAddress);
         return offset + len <= file.size();
      }
   }
   return false;
}

// The file bytes from the last identify_exe call, kept for exe_code_matches_disk.
static std::vector<unsigned char> g_file;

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
   if (id.recognized) g_file = std::move(file);
   return id;
}

bool exe_code_matches_disk(uintptr_t exe_base, uintptr_t unrelocated_va, size_t len)
{
   constexpr size_t kMaxLen = 64;
   if (g_file.empty() || len == 0 || len > kMaxLen) return false;

   PeView pe;
   if (!parse_pe(g_file, pe)) return false;

   const uint32_t image_base = pe.nt->OptionalHeader.ImageBase;
   if (unrelocated_va < image_base) return false;
   const uint32_t rva = (uint32_t)(unrelocated_va - image_base);

   size_t offset = 0;
   if (!rva_to_offset(g_file, pe, rva, len, offset)) return false;

   unsigned char expected[kMaxLen];
   memcpy(expected, g_file.data() + offset, len);

   // Windows moved the .exe, so absolute addresses inside the code were
   // rewritten in memory. Apply the same fix-ups to the disk copy before
   // comparing, using the .exe's own relocation table.
   const uint32_t delta = (uint32_t)exe_base - image_base;
   if (delta != 0) {
      const IMAGE_DATA_DIRECTORY& dir =
         pe.nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
      size_t dir_offset = 0;
      if (dir.Size == 0 || !rva_to_offset(g_file, pe, dir.VirtualAddress, dir.Size, dir_offset))
         return false;

      size_t pos = 0;
      while (pos + sizeof(IMAGE_BASE_RELOCATION) <= dir.Size) {
         auto block = (const IMAGE_BASE_RELOCATION*)(g_file.data() + dir_offset + pos);
         if (block->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION) || pos + block->SizeOfBlock > dir.Size)
            return false;

         const size_t entries = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
         auto entry = (const WORD*)(block + 1);
         for (size_t i = 0; i < entries; i++) {
            if ((entry[i] >> 12) != IMAGE_REL_BASED_HIGHLOW) continue;
            const uint32_t fix_rva = block->VirtualAddress + (entry[i] & 0x0FFF);
            if (fix_rva + 4 <= rva || fix_rva >= rva + len) continue;

            size_t fix_offset = 0;
            if (!rva_to_offset(g_file, pe, fix_rva, 4, fix_offset)) return false;
            uint32_t value;
            memcpy(&value, g_file.data() + fix_offset, 4);
            value += delta;

            const unsigned char* bytes = (const unsigned char*)&value;
            for (uint32_t k = 0; k < 4; k++) {
               const uint32_t at = fix_rva + k;
               if (at >= rva && at < rva + len) expected[at - rva] = bytes[k];
            }
         }
         pos += block->SizeOfBlock;
      }
   }

   return memcmp((const void*)(exe_base + rva), expected, len) == 0;
}

void exe_release_file()
{
   std::vector<unsigned char>().swap(g_file);
}
