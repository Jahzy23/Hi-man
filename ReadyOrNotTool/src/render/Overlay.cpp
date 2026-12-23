#include "Overlay.h"

#include <cstdio>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <d3d11.h>
#include <dxgi.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include "../core/Log.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam,
                                                             LPARAM lParam);

namespace ron::render {
namespace {

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
ID3D11RenderTargetView* g_renderTarget = nullptr;
WNDPROC g_originalWndProc = nullptr;
HWND g_hookedWindow = nullptr;
Overlay* g_activeOverlay = nullptr;

constexpr int kMenuToggleKey = VK_INSERT;

LRESULT CALLBACK OverlayWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_KEYDOWN && wParam == kMenuToggleKey) {
        if (g_activeOverlay != nullptr) g_activeOverlay->ToggleMenu();
        return 0;
    }

    // Losing focus must not leave ImGui believing a key or button is still
    // held, which would otherwise keep feeding the game phantom input.
    if (message == WM_KILLFOCUS || message == WM_ACTIVATEAPP) {
        if (ImGui::GetCurrentContext() != nullptr) ImGui::GetIO().ClearInputKeys();
    }

    if (g_activeOverlay != nullptr && g_activeOverlay->MenuVisible() &&
        ImGui::GetCurrentContext() != nullptr) {
        ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam);
        const ImGuiIO& io = ImGui::GetIO();
        // Swallow input the menu is using so it does not reach the game too.
        if (io.WantCaptureMouse && message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) return 1;
        if (io.WantCaptureKeyboard && message >= WM_KEYFIRST && message <= WM_KEYLAST) return 1;
    }

    return CallWindowProcW(g_originalWndProc, window, message, wParam, lParam);
}

bool CreateTargetFromSwapChain(IDXGISwapChain* swapChain, int& outWidth, int& outHeight) {
    if (swapChain == nullptr || g_device == nullptr) return false;

    ID3D11Texture2D* backBuffer = nullptr;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) || backBuffer == nullptr) {
        return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    backBuffer->GetDesc(&desc);
    outWidth = static_cast<int>(desc.Width);
    outHeight = static_cast<int>(desc.Height);

    const HRESULT hr = g_device->CreateRenderTargetView(backBuffer, nullptr, &g_renderTarget);
    backBuffer->Release();
    return SUCCEEDED(hr) && g_renderTarget != nullptr;
}

}  // namespace

void SetActiveOverlay(Overlay* overlay) { g_activeOverlay = overlay; }
Overlay* ActiveOverlay() { return g_activeOverlay; }

bool Overlay::Initialise(IDXGISwapChain* swapChain, std::string* outError) {
    if (ready_) return true;
    if (swapChain == nullptr) {
        if (outError) *outError = "swap chain is null";
        return false;
    }

    // Which API does this swap chain belong to? Present is shared between
    // D3D11 and D3D12, so this is the first point at which it can be told.
    if (FAILED(swapChain->GetDevice(IID_PPV_ARGS(&g_device))) || g_device == nullptr) {
        if (outError) {
            *outError = "swap chain is not a D3D11 swap chain. D3D12 is not implemented: the hook "
                        "point is shared, but the ImGui backend and a command queue are not. Launch "
                        "the game on D3D11, or implement the DX12 backend.";
        }
        Shutdown();
        return false;
    }
    g_device->GetImmediateContext(&g_context);
    if (g_context == nullptr) {
        if (outError) *outError = "could not get the immediate context";
        Shutdown();
        return false;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapChain->GetDesc(&desc)) || desc.OutputWindow == nullptr) {
        if (outError) *outError = "could not read the swap chain description";
        Shutdown();
        return false;
    }
    window_ = desc.OutputWindow;

    if (!CreateTargetFromSwapChain(swapChain, width_, height_)) {
        if (outError) *outError = "could not create a render target view for the backbuffer";
        Shutdown();
        return false;
    }

    IMGUI_CHECKVERSION();
    if (ImGui::CreateContext() == nullptr) {
        if (outError) *outError = "ImGui::CreateContext failed";
        Shutdown();
        return false;
    }
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // do not drop an ini file in the game directory
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();

    if (!ImGui_ImplWin32_Init(window_)) {
        if (outError) *outError = "ImGui_ImplWin32_Init failed";
        Shutdown();
        return false;
    }
    if (!ImGui_ImplDX11_Init(g_device, g_context)) {
        if (outError) *outError = "ImGui_ImplDX11_Init failed";
        Shutdown();
        return false;
    }
    backendInitialised_ = true;

    g_originalWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        static_cast<HWND>(window_), GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&OverlayWndProc)));
    if (g_originalWndProc == nullptr) {
        if (outError) {
            *outError = "SetWindowLongPtrW failed: " + core::FormatWin32Error(GetLastError());
        }
        Shutdown();
        return false;
    }
    g_hookedWindow = static_cast<HWND>(window_);

    ready_ = true;
    RON_LOG_INFO("Overlay: ready on D3D11, %dx%d, hwnd=%p", width_, height_, window_);
    return true;
}

void Overlay::Shutdown() {
    // Unhook the window first: once the backend is gone the procedure must not
    // be reachable.
    if (g_originalWndProc != nullptr && g_hookedWindow != nullptr) {
        SetWindowLongPtrW(g_hookedWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_originalWndProc));
        g_originalWndProc = nullptr;
        g_hookedWindow = nullptr;
    }

    if (backendInitialised_) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        backendInitialised_ = false;
    }
    if (ImGui::GetCurrentContext() != nullptr) ImGui::DestroyContext();

    ReleaseTargets();
    if (g_context != nullptr) { g_context->Release(); g_context = nullptr; }
    if (g_device != nullptr) { g_device->Release(); g_device = nullptr; }

    window_ = nullptr;
    width_ = 0;
    height_ = 0;
    ready_ = false;
}

void Overlay::ReleaseTargets() {
    if (g_renderTarget != nullptr) {
        g_renderTarget->Release();
        g_renderTarget = nullptr;
    }
}

void Overlay::RebuildTargets(IDXGISwapChain* swapChain) {
    ReleaseTargets();
    if (!CreateTargetFromSwapChain(swapChain, width_, height_)) {
        RON_LOG_ERROR("Overlay: failed to rebuild the render target after a resize");
        return;
    }
    RON_LOG_INFO("Overlay: resized to %dx%d", width_, height_);
}

void Overlay::ToggleMenu() {
    menuVisible_ = !menuVisible_;
    if (ImGui::GetCurrentContext() != nullptr) ImGui::GetIO().ClearInputKeys();
}

void Overlay::BeginFrame() {
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
}

void Overlay::DrawEsp(const std::vector<features::EspItem>& items, const OverlayColours& colours) {
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    if (draw == nullptr) return;

    for (const features::EspItem& item : items) {
        if (item.hasSnapline) {
            draw->AddLine(ImVec2(static_cast<float>(item.snaplineFrom.x),
                                 static_cast<float>(item.snaplineFrom.y)),
                          ImVec2(static_cast<float>(item.snaplineTo.x),
                                 static_cast<float>(item.snaplineTo.y)),
                          colours.snapline, 1.0f);
        }

        if (item.hasBox) {
            // Dark outline first so the box stays readable against any
            // background, then the box itself inside it.
            draw->AddRect(ImVec2(item.box.left - 1.0f, item.box.top - 1.0f),
                          ImVec2(item.box.right + 1.0f, item.box.bottom + 1.0f), colours.boxOutline,
                          0.0f, 0, 3.0f);
            draw->AddRect(ImVec2(item.box.left, item.box.top), ImVec2(item.box.right, item.box.bottom),
                          colours.box, 0.0f, 0, 1.0f);
        }

        if (item.hasHealthBar && item.hasBox) {
            constexpr float kBarWidth = 3.0f;
            const float left = item.box.left - 5.0f;
            const float height = item.box.Height();
            const float filled = height * item.healthFraction;
            const uint32_t colour = item.healthFraction > 0.35f ? colours.healthGood : colours.healthLow;

            draw->AddRectFilled(ImVec2(left - 1.0f, item.box.top - 1.0f),
                                ImVec2(left + kBarWidth + 1.0f, item.box.bottom + 1.0f),
                                colours.boxOutline);
            draw->AddRectFilled(ImVec2(left, item.box.bottom - filled),
                                ImVec2(left + kBarWidth, item.box.bottom), colour);
        }

        if (!item.label.empty()) {
            const ImVec2 at(static_cast<float>(item.labelAt.x), static_cast<float>(item.labelAt.y));
            draw->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), colours.boxOutline, item.label.c_str());
            draw->AddText(at, colours.label, item.label.c_str());
        }
    }
}

void Overlay::EndFrame() {
    ImGui::Render();
    if (g_context != nullptr && g_renderTarget != nullptr) {
        g_context->OMSetRenderTargets(1, &g_renderTarget, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
}

}  // namespace ron::render
