// The ImGui overlay: device resources, window input, and the drawing of one
// frame's ESP list plus the menu.
//
// Resource ownership is the whole point of this class. The render target view
// is created from the swap chain's backbuffer and must be released before
// ResizeBuffers and rebuilt after it, or the resize fails. Initialisation
// failure and shutdown both go through Shutdown().
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../features/Esp.h"

struct IDXGISwapChain;

namespace ron::render {

struct OverlayColours {
    uint32_t box = 0xFF4FD6FF;        // ABGR as ImGui expects
    uint32_t boxOutline = 0xC0000000;
    uint32_t label = 0xFFFFFFFF;
    uint32_t healthGood = 0xFF4FEF4F;
    uint32_t healthLow = 0xFF4F4FEF;
    uint32_t snapline = 0x804FD6FF;
};

class Overlay {
  public:
    // Called on the first Present. Works out which graphics API the swap chain
    // belongs to and sets up the matching ImGui backend.
    bool Initialise(IDXGISwapChain* swapChain, std::string* outError);
    void Shutdown();

    bool IsReady() const { return ready_; }

    // Backbuffer lifetime around ResizeBuffers.
    void ReleaseTargets();
    void RebuildTargets(IDXGISwapChain* swapChain);

    void BeginFrame();
    void DrawEsp(const std::vector<features::EspItem>& items, const OverlayColours& colours);
    void EndFrame();

    // Viewport size in physical pixels, read from the swap chain.
    int Width() const { return width_; }
    int Height() const { return height_; }
    void* Window() const { return window_; }

    bool MenuVisible() const { return menuVisible_; }
    void ToggleMenu();

  private:
    bool ready_ = false;
    bool backendInitialised_ = false;
    void* window_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    bool menuVisible_ = true;
};

// Set once at startup so the window procedure can reach the overlay.
void SetActiveOverlay(Overlay* overlay);
Overlay* ActiveOverlay();

}  // namespace ron::render
