// Module identity and bounds.
//
// Every offset in offsets.ini was measured against one specific build. Loading
// it against a different build produces addresses that are inside the process
// but point at the wrong thing, which is the worst kind of wrong: it does not
// crash, it reads plausible nonsense. So the tool refuses to arm its features
// until the module it is sitting in matches what the config says it was
// measured against.
#pragma once

#include <cstdint>
#include <string>

namespace ron::core {

struct ModuleInfo {
    uintptr_t base = 0;
    uint64_t imageSize = 0;     // SizeOfImage from the optional header
    std::string name;           // file name only, no directory
    std::wstring fullPath;

    uintptr_t textBegin = 0;    // executable section, for signature scanning
    uintptr_t textEnd = 0;

    uint32_t timeDateStamp = 0;
    uint32_t checkSum = 0;

    bool IsValid() const { return base != 0 && imageSize != 0; }
    bool Contains(uintptr_t address) const {
        return IsValid() && address >= base && address < base + imageSize;
    }
    bool ContainsRange(uintptr_t address, uint64_t size) const {
        return IsValid() && address >= base && size <= imageSize &&
               address <= base + imageSize - size;
    }
    // Converts an RVA from the config into a runtime address, rejecting any
    // RVA that does not land inside the image.
    bool RvaToVa(uint64_t rva, uintptr_t& out) const {
        if (!IsValid() || rva >= imageSize) return false;
        out = base + static_cast<uintptr_t>(rva);
        return true;
    }
};

// Reads the headers of the process's main executable.
bool QueryMainModule(ModuleInfo& outInfo, std::string* outError);

// Reads the headers of a named loaded module, e.g. L"d3d11.dll".
bool QueryModule(const wchar_t* moduleName, ModuleInfo& outInfo, std::string* outError);

// Compares a module against what the config recorded. An empty expectedName or
// a zero expectedSize skips that half of the check and produces a warning
// rather than a failure, so a config can be used before the size is known --
// but the caller is told the identity is unproven.
struct IdentityCheck {
    bool nameMatches = false;
    bool sizeMatches = false;
    bool nameChecked = false;
    bool sizeChecked = false;
    std::string detail;

    bool Proven() const { return nameChecked && nameMatches && sizeChecked && sizeMatches; }
};

IdentityCheck CheckIdentity(const ModuleInfo& info, const std::string& expectedName,
                            uint64_t expectedImageSize);

}  // namespace ron::core
