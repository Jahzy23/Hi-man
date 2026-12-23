#include "Hook.h"

#include <MinHook.h>

#include "../core/Log.h"

namespace ron::hooks {
namespace {

int g_initCount = 0;

const char* StatusName(MH_STATUS status) { return MH_StatusToString(status); }

}  // namespace

bool Initialise(std::string* outError) {
    if (g_initCount > 0) {
        ++g_initCount;
        return true;
    }
    const MH_STATUS status = MH_Initialize();
    if (status != MH_OK) {
        if (outError) *outError = std::string("MH_Initialize failed: ") + StatusName(status);
        return false;
    }
    g_initCount = 1;
    return true;
}

void Uninitialise() {
    if (g_initCount == 0) return;
    if (--g_initCount == 0) MH_Uninitialize();
}

HookBatch::~HookBatch() { RemoveAll(); }

bool HookBatch::Add(const char* name, void* target, void* detour, void** outOriginal,
                    std::string* outError) {
    if (target == nullptr || detour == nullptr) {
        if (outError) *outError = std::string(name) + ": null target or detour";
        return false;
    }

    const MH_STATUS status = MH_CreateHook(target, detour, outOriginal);
    if (status != MH_OK) {
        if (outError) {
            *outError = std::string("MH_CreateHook(") + name + ") failed: " + StatusName(status);
        }
        // Anything already added stays owned by this batch; the caller is
        // expected to destroy it, which removes them.
        return false;
    }
    entries_.push_back(Entry{name, target});
    return true;
}

bool HookBatch::EnableAll(std::string* outError) {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const MH_STATUS status = MH_EnableHook(entries_[i].target);
        if (status != MH_OK) {
            if (outError) {
                *outError = std::string("MH_EnableHook(") + entries_[i].name +
                            ") failed: " + StatusName(status);
            }
            // Roll back the ones enabled before this point, then drop the lot.
            for (std::size_t j = 0; j < i; ++j) MH_DisableHook(entries_[j].target);
            RemoveAll();
            return false;
        }
    }
    enabled_ = !entries_.empty();
    return enabled_;
}

void HookBatch::RemoveAll() {
    for (const Entry& entry : entries_) {
        MH_DisableHook(entry.target);
        MH_RemoveHook(entry.target);
        RON_LOG_DEBUG("HookBatch: removed %s", entry.name.c_str());
    }
    entries_.clear();
    enabled_ = false;
}

}  // namespace ron::hooks
