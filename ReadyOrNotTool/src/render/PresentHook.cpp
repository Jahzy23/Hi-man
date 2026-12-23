#include "PresentHook.h"

#include <atomic>
#include <cstdio>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <d3d11.h>
#include <dxgi.h>

#include "../core/Log.h"
#include "../hooks/Hook.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace ron::render {
namespace {

// IDXGISwapChain vtable slots. IUnknown(3) + IDXGIObject(4) + IDXGIDeviceSubObject(1)
// puts Present at 8 and ResizeBuffers at 13.
constexpr std::size_t kPresentSlot = 8;
constexpr std::size_t kResizeBuffersSlot = 13;

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT,
                                                    UINT);

PresentFn g_originalPresent = nullptr;
ResizeBuffersFn g_originalResizeBuffers = nullptr;

PresentCallbacks g_callbacks;
hooks::HookBatch* g_batch = nullptr;
std::atomic<int> g_insideDetour{0};
std::atomic<bool> g_active{false};

// Holds a thread-count while a detour body runs, so unload can wait for the
// detours to drain instead of assuming they have.
struct DetourGuard {
    DetourGuard() { g_insideDetour.fetch_add(1, std::memory_order_acquire); }
    ~DetourGuard() { g_insideDetour.fetch_sub(1, std::memory_order_release); }
};

HRESULT STDMETHODCALLTYPE PresentDetour(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags) {
    DetourGuard guard;
    if (g_active.load(std::memory_order_relaxed) && g_callbacks.onPresent) {
        g_callbacks.onPresent(swapChain);
    }
    return g_originalPresent(swapChain, syncInterval, flags);
}

HRESULT STDMETHODCALLTYPE ResizeBuffersDetour(IDXGISwapChain* swapChain, UINT bufferCount, UINT width,
                                              UINT height, DXGI_FORMAT format, UINT flags) {
    DetourGuard guard;
    if (g_active.load(std::memory_order_relaxed) && g_callbacks.onResizeBegin) {
        g_callbacks.onResizeBegin();
    }
    const HRESULT result = g_originalResizeBuffers(swapChain, bufferCount, width, height, format, flags);
    if (SUCCEEDED(result) && g_active.load(std::memory_order_relaxed) && g_callbacks.onResizeEnd) {
        g_callbacks.onResizeEnd(swapChain);
    }
    return result;
}

// A hidden window and a throwaway swap chain, purely to read the vtable.
class VtableProbe {
  public:
    ~VtableProbe() { Release(); }

    bool Acquire(void*** outVtable, std::string* outError) {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = DefWindowProcW;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = L"RonVtableProbe";
        atom_ = RegisterClassExW(&windowClass);
        if (atom_ == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            if (outError) *outError = "RegisterClassExW failed: " + core::FormatWin32Error(GetLastError());
            return false;
        }

        window_ = CreateWindowExW(0, L"RonVtableProbe", L"", WS_OVERLAPPEDWINDOW, 0, 0, 16, 16, nullptr,
                                  nullptr, windowClass.hInstance, nullptr);
        if (window_ == nullptr) {
            if (outError) *outError = "CreateWindowExW failed: " + core::FormatWin32Error(GetLastError());
            return false;
        }

        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferCount = 1;
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BufferDesc.Width = 16;
        desc.BufferDesc.Height = 16;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.OutputWindow = window_;
        desc.SampleDesc.Count = 1;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL obtained{};
        const HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
            static_cast<UINT>(sizeof(levels) / sizeof(levels[0])), D3D11_SDK_VERSION, &desc,
            &swapChain_, &device_, &obtained, &context_);
        if (FAILED(hr) || swapChain_ == nullptr) {
            if (outError) {
                char buffer[128];
                std::snprintf(buffer, sizeof(buffer),
                              "D3D11CreateDeviceAndSwapChain failed: 0x%08lX", static_cast<unsigned long>(hr));
                *outError = buffer;
            }
            return false;
        }

        *outVtable = *reinterpret_cast<void***>(swapChain_);
        return true;
    }

    void Release() {
        if (context_ != nullptr) { context_->Release(); context_ = nullptr; }
        if (swapChain_ != nullptr) { swapChain_->Release(); swapChain_ = nullptr; }
        if (device_ != nullptr) { device_->Release(); device_ = nullptr; }
        if (window_ != nullptr) { DestroyWindow(window_); window_ = nullptr; }
        if (atom_ != 0) {
            UnregisterClassW(L"RonVtableProbe", GetModuleHandleW(nullptr));
            atom_ = 0;
        }
    }

  private:
    ATOM atom_ = 0;
    HWND window_ = nullptr;
    IDXGISwapChain* swapChain_ = nullptr;
    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
};

}  // namespace

bool InstallPresentHook(PresentCallbacks callbacks, std::string* outError) {
    if (g_batch != nullptr) {
        if (outError) *outError = "present hook is already installed";
        return false;
    }

    void** vtable = nullptr;
    {
        VtableProbe probe;
        if (!probe.Acquire(&vtable, outError)) return false;
        // The vtable belongs to the COM class, not the instance, so it stays
        // valid after the probe swap chain is released.
    }
    if (vtable == nullptr) {
        if (outError) *outError = "could not read the swap chain vtable";
        return false;
    }

    if (!hooks::Initialise(outError)) return false;

    auto batch = new hooks::HookBatch();
    g_callbacks = std::move(callbacks);

    bool ok = batch->Add("IDXGISwapChain::Present", vtable[kPresentSlot],
                         reinterpret_cast<void*>(&PresentDetour),
                         reinterpret_cast<void**>(&g_originalPresent), outError);
    if (ok) {
        ok = batch->Add("IDXGISwapChain::ResizeBuffers", vtable[kResizeBuffersSlot],
                        reinterpret_cast<void*>(&ResizeBuffersDetour),
                        reinterpret_cast<void**>(&g_originalResizeBuffers), outError);
    }
    if (ok) ok = batch->EnableAll(outError);

    if (!ok) {
        // Same teardown path as a normal shutdown.
        delete batch;
        g_callbacks = PresentCallbacks{};
        g_originalPresent = nullptr;
        g_originalResizeBuffers = nullptr;
        hooks::Uninitialise();
        return false;
    }

    g_batch = batch;
    g_active.store(true, std::memory_order_release);
    RON_LOG_INFO("PresentHook: installed (Present=%p ResizeBuffers=%p)", vtable[kPresentSlot],
                 vtable[kResizeBuffersSlot]);
    return true;
}

bool RemovePresentHook(unsigned long timeoutMs) {
    if (g_batch == nullptr) return true;

    // Stop running callback bodies first, then unpatch, then wait for any
    // thread still inside a detour to come out.
    g_active.store(false, std::memory_order_release);
    g_batch->RemoveAll();

    const unsigned long deadline = GetTickCount() + timeoutMs;
    while (g_insideDetour.load(std::memory_order_acquire) > 0) {
        if (GetTickCount() > deadline) {
            RON_LOG_ERROR("PresentHook: %d thread(s) still inside a detour after %lu ms; the module "
                          "must stay loaded",
                          g_insideDetour.load(std::memory_order_acquire), timeoutMs);
            return false;
        }
        Sleep(10);
    }

    delete g_batch;
    g_batch = nullptr;
    g_callbacks = PresentCallbacks{};
    g_originalPresent = nullptr;
    g_originalResizeBuffers = nullptr;
    hooks::Uninitialise();
    RON_LOG_INFO("PresentHook: removed cleanly");
    return true;
}

bool IsBusy() { return g_insideDetour.load(std::memory_order_acquire) > 0; }

}  // namespace ron::render
