// Entry point.
//
// DllMain does nothing but spawn a thread: the loader lock is held during
// DLL_PROCESS_ATTACH, and creating a D3D device or hooking anything from in
// there deadlocks.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <string>

#include "Tool.h"
#include "core/Log.h"
#include "render/PresentHook.h"

namespace {

HMODULE g_selfModule = nullptr;

DWORD WINAPI StartupThread(LPVOID) {
    std::string error;
    if (!ron::Tool::Instance().Startup(g_selfModule, &error)) {
        RON_LOG_ERROR("Startup failed: %s", error.c_str());
        ron::core::LogShutdown();
        FreeLibraryAndExitThread(g_selfModule, 1);
    }

    // Wait for the menu's Unload button, then tear down.
    while (!ron::Tool::Instance().WantsUnload()) {
        if (GetAsyncKeyState(VK_END) & 0x8000) break;
        Sleep(50);
    }

    ron::Tool::Instance().Shutdown();

    // Only unload when the detours have provably drained. If they have not,
    // staying loaded leaks a module; unloading crashes the game.
    if (ron::render::IsBusy()) {
        RON_LOG_ERROR("Unload refused: a detour is still executing. The module stays loaded.");
        return 1;
    }
    FreeLibraryAndExitThread(g_selfModule, 0);
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_selfModule = module;
        DisableThreadLibraryCalls(module);
        const HANDLE thread = CreateThread(nullptr, 0, &StartupThread, nullptr, 0, nullptr);
        if (thread != nullptr) CloseHandle(thread);
    }
    return TRUE;
}
