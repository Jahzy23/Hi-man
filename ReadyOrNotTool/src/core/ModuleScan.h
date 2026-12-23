// Signature scanning over a loaded module's executable section.
#pragma once

#include <cstdint>
#include <string>

#include "ModuleInfo.h"
#include "PatternScan.h"

namespace ron::core {

// Scans the module's executable section for a pattern.
//
// requireUnique is on by default: a signature that matches twice does not
// identify the site it was written for, and silently taking the first match is
// how a resolver ends up pointing at the wrong function. Switch it off only
// when the duplicate is understood.
//
// Returns 0 on failure and, when outError is given, says why.
uintptr_t ScanModule(const ModuleInfo& module, const std::string& patternText,
                     bool requireUnique = true, std::string* outError = nullptr);

// Scans, then resolves a RIP-relative operand at the match, which is how UE's
// globals are normally reached:
//   48 8B 05 ?? ?? ?? ??    mov rax, [rip+disp32]    -> dispOffset 3, length 7
// Returns 0 on failure. The resolved address is checked to be inside the module.
uintptr_t ScanForRipRelative(const ModuleInfo& module, const std::string& patternText,
                             std::size_t displacementOffset, std::size_t instructionLength,
                             bool requireUnique = true, std::string* outError = nullptr);

}  // namespace ron::core
