// Ties the pieces together and owns the per-frame work.
#pragma once

#include <string>
#include <vector>

#include "config/Offsets.h"
#include "core/ModuleInfo.h"
#include "features/Aim.h"
#include "features/Esp.h"
#include "render/Overlay.h"
#include "sdk/NameResolver.h"
#include "sdk/WorldSnapshot.h"

struct IDXGISwapChain;

namespace ron {

class Tool {
  public:
    static Tool& Instance();

    // Runs on the loader thread: reads the config, checks module identity and
    // installs the hooks. Returns false with a reason on failure, having
    // already undone anything it managed to do.
    bool Startup(void* selfModule, std::string* outError);
    void Shutdown();

    void OnPresent(IDXGISwapChain* swapChain);
    void OnResizeBegin();
    void OnResizeEnd(IDXGISwapChain* swapChain);

    bool WantsUnload() const { return wantsUnload_; }

  private:
    void DrawMenu();
    void ReloadOffsets();
    bool ResolveGlobals(std::string* outError);

    std::wstring configPath_;
    std::wstring logPath_;

    config::OffsetTable offsets_;
    config::LoadResult loadResult_;
    core::ModuleInfo module_;
    core::IdentityCheck identity_;

    uintptr_t gWorldAddress_ = 0;
    uintptr_t namePoolAddress_ = 0;
    std::string globalsError_;

    sdk::NameResolver names_;
    sdk::SnapshotSettings snapshotSettings_;
    sdk::WorldSnapshot snapshot_;

    features::EspSettings esp_;
    features::AimSettings aim_;
    features::AimApplier aimApplier_;
    render::OverlayColours colours_;
    render::Overlay overlay_;

    uintptr_t lastAimActor_ = 0;
    features::AimDecision lastDecision_;

    // The user can override the identity check, but has to do it deliberately
    // and is told what it means.
    bool overrideIdentity_ = false;
    bool overlayFailed_ = false;
    std::string overlayError_;
    bool wantsUnload_ = false;

    // Scratch for the class-filter editor in the menu.
    char filterInput_[128] = {};
};

}  // namespace ron
