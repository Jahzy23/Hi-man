// Parser for offsets.ini.
//
// The format exists so a new game build needs a new text file, not a rebuild,
// and so every number carries its kind and its provenance:
//
//   [module]
//   name  = ReadyOrNot-Win64-Shipping.exe
//   size  = 0x5A3B000          ; SizeOfImage, for identity checking
//   build = 1.0 build 12345
//
//   [offsets]
//   GWorld                 = 0x5F2A1C8 ; kind=rva    ; src=Dumper-7 on build 12345
//   UWorld_PersistentLevel = 0x30      ; kind=struct ; src=Dumper-7 on build 12345
//
// kind and src are both REQUIRED on every offset line. An offset without a
// recorded source is the exact failure this project is built to avoid, so the
// parser refuses it rather than loading it.
//
// Pure: no file or platform access. Covered by tests/test_offsetsfile.cpp.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Offsets.h"

namespace ron::config {

struct LoadResult {
    bool ok = false;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;

    std::string moduleName;        // empty if the file did not say
    uint64_t expectedImageSize = 0;  // 0 if the file did not say
    std::string buildTag;
    std::size_t loadedCount = 0;
};

// Parses text into table. Values already in the table are overwritten only by
// lines that parse; a failing line leaves the previous value alone and appends
// an error. ok is true only when there were no errors at all.
bool LoadOffsetsIni(std::string_view text, OffsetTable& table, LoadResult& outResult);

// Parses "0x1A2B", "1A2Bh"-free decimal "6699", rejecting anything else
// including empty input, signs and trailing characters.
bool ParseNumber(std::string_view text, uint64_t& outValue);

// Maps "rva", "va", "struct", "file", "scalar" onto ValueKind. Returns
// ValueKind::Unset for anything else.
ValueKind ParseKind(std::string_view text);

// Writes a template file listing every key as a commented-out line with its
// purpose and recipe, so a fresh build can be filled in from the dump.
std::string GenerateTemplateIni();

}  // namespace ron::config
