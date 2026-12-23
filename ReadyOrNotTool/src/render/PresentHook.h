// IDXGISwapChain::Present and ResizeBuffers hooks.
//
// Present sits on IDXGISwapChain, which both D3D11 and D3D12 use, so the hook
// point is the same for either. What differs is the ImGui backend, so the
// overlay asks the swap chain which device it belongs to on the first frame.
//
// The vtable is read from a throwaway swap chain created on a hidden window,
// rather than from the game's, so installing the hook never depends on finding
// the game's own swap chain first.
#pragma once

#include <functional>
#include <string>

struct IDXGISwapChain;

namespace ron::render {

struct PresentCallbacks {
    // Called on every Present, before the original runs.
    std::function<void(IDXGISwapChain*)> onPresent;
    // Called before and after ResizeBuffers, so views on the backbuffer can be
    // dropped and rebuilt. Anything holding a backbuffer reference across
    // ResizeBuffers makes the call fail with DXGI_ERROR_INVALID_CALL.
    std::function<void()> onResizeBegin;
    std::function<void(IDXGISwapChain*)> onResizeEnd;
};

bool InstallPresentHook(PresentCallbacks callbacks, std::string* outError);

// Removes the hooks and waits for threads already inside them to leave.
// Returns false if they have not all left within timeoutMs, in which case the
// module must stay loaded: a detour that is still reachable after the code it
// jumps to has been unmapped is an immediate crash.
bool RemovePresentHook(unsigned long timeoutMs = 2000);

// True while at least one thread is executing inside a detour.
bool IsBusy();

}  // namespace ron::render
