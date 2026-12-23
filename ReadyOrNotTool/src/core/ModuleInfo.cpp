#include "ModuleInfo.h"

#include <cctype>
#include <cstddef>
#include <cstdio>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "Log.h"
#include "SafeMemory.h"

namespace ron::core {
namespace {

std::string NarrowFileName(const std::wstring& path) {
    std::size_t begin = path.find_last_of(L"\\/");
    const std::wstring fileName = (begin == std::wstring::npos) ? path : path.substr(begin + 1);

    std::string narrow;
    narrow.reserve(fileName.size());
    for (const wchar_t c : fileName) {
        narrow.push_back(c < 128 ? static_cast<char>(c) : '?');
    }
    return narrow;
}

bool EqualsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool FillFromHandle(HMODULE module, ModuleInfo& outInfo, std::string* outError) {
    if (module == nullptr) {
        if (outError) *outError = "module handle is null";
        return false;
    }
    const uintptr_t base = reinterpret_cast<uintptr_t>(module);

    IMAGE_DOS_HEADER dos{};
    if (!mem::Read(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE) {
        if (outError) *outError = "no DOS header at the module base";
        return false;
    }
    if (dos.e_lfanew <= 0 || dos.e_lfanew > 0x1000) {
        if (outError) *outError = "implausible e_lfanew";
        return false;
    }

    IMAGE_NT_HEADERS64 nt{};
    if (!mem::Read(base + static_cast<uintptr_t>(dos.e_lfanew), nt) ||
        nt.Signature != IMAGE_NT_SIGNATURE) {
        if (outError) *outError = "no NT headers";
        return false;
    }
    if (nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) {
        if (outError) *outError = "module is not x64";
        return false;
    }

    outInfo = ModuleInfo{};
    outInfo.base = base;
    outInfo.imageSize = nt.OptionalHeader.SizeOfImage;
    outInfo.timeDateStamp = nt.FileHeader.TimeDateStamp;
    outInfo.checkSum = nt.OptionalHeader.CheckSum;

    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    if (length != 0 && length < MAX_PATH) {
        outInfo.fullPath.assign(path, length);
        outInfo.name = NarrowFileName(outInfo.fullPath);
    }

    // Locate the first executable section; that is where code signatures live
    // and scanning only it avoids megabytes of read-only data.
    const uintptr_t sectionBase = base + static_cast<uintptr_t>(dos.e_lfanew) +
                                  offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                                  nt.FileHeader.SizeOfOptionalHeader;
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER section{};
        if (!mem::Read(sectionBase + static_cast<uintptr_t>(i) * sizeof(IMAGE_SECTION_HEADER),
                       section)) {
            break;
        }
        if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0) continue;
        const uint64_t size = section.Misc.VirtualSize != 0 ? section.Misc.VirtualSize
                                                            : section.SizeOfRawData;
        if (size == 0 || section.VirtualAddress >= outInfo.imageSize) continue;
        outInfo.textBegin = base + section.VirtualAddress;
        outInfo.textEnd = outInfo.textBegin + static_cast<uintptr_t>(size);
        break;
    }

    if (outInfo.textBegin == 0) {
        if (outError) *outError = "no executable section found";
        return false;
    }
    return true;
}

}  // namespace

bool QueryMainModule(ModuleInfo& outInfo, std::string* outError) {
    return FillFromHandle(GetModuleHandleW(nullptr), outInfo, outError);
}

bool QueryModule(const wchar_t* moduleName, ModuleInfo& outInfo, std::string* outError) {
    HMODULE module = GetModuleHandleW(moduleName);
    if (module == nullptr) {
        if (outError) *outError = "module is not loaded: " + FormatWin32Error(GetLastError());
        return false;
    }
    return FillFromHandle(module, outInfo, outError);
}

IdentityCheck CheckIdentity(const ModuleInfo& info, const std::string& expectedName,
                            uint64_t expectedImageSize) {
    IdentityCheck result;

    if (!expectedName.empty()) {
        result.nameChecked = true;
        result.nameMatches = EqualsIgnoreCase(info.name, expectedName);
        if (!result.nameMatches) {
            result.detail += "module name is '" + info.name + "', config expects '" + expectedName + "'. ";
        }
    } else {
        result.detail += "config records no module name, identity unproven. ";
    }

    if (expectedImageSize != 0) {
        result.sizeChecked = true;
        result.sizeMatches = (info.imageSize == expectedImageSize);
        if (!result.sizeMatches) {
            char buffer[192];
            std::snprintf(buffer, sizeof(buffer),
                          "image size is 0x%llX, config expects 0x%llX -- different build. ",
                          static_cast<unsigned long long>(info.imageSize),
                          static_cast<unsigned long long>(expectedImageSize));
            result.detail += buffer;
        }
    } else {
        result.detail += "config records no image size, build identity unproven. ";
    }

    return result;
}

}  // namespace ron::core
