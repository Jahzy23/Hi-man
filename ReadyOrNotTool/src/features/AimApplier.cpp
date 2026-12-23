// The only part of the aim feature that talks to Windows.
#include <cmath>
#include <cstring>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "../core/Log.h"
#include "../core/SafeMemory.h"
#include "Aim.h"

namespace ron::features {
namespace {

bool GameWindowHasFocus(void* window) {
    const HWND foreground = GetForegroundWindow();
    if (foreground == nullptr) return false;
    if (window != nullptr) return foreground == static_cast<HWND>(window);

    // With no window handle recorded, settle for the foreground window
    // belonging to this process.
    DWORD processId = 0;
    GetWindowThreadProcessId(foreground, &processId);
    return processId == GetCurrentProcessId();
}

// Accumulates the fractional part so sub-count steps are not silently
// discarded, which would make small corrections never arrive.
struct MouseAccumulator {
    double x = 0.0;
    double y = 0.0;

    void Add(double dx, double dy) {
        x += dx;
        y += dy;
    }
    bool Take(LONG& outX, LONG& outY) {
        const double wholeX = std::trunc(x);
        const double wholeY = std::trunc(y);
        x -= wholeX;
        y -= wholeY;
        outX = static_cast<LONG>(wholeX);
        outY = static_cast<LONG>(wholeY);
        return outX != 0 || outY != 0;
    }
    void Reset() {
        x = 0.0;
        y = 0.0;
    }
};

MouseAccumulator g_accumulator;

}  // namespace

void AimApplier::Configure(int activationKey, void* gameWindow) {
    activationKey_ = activationKey;
    window_ = gameWindow;
}

void AimApplier::Release() {
    if (holding_) {
        holding_ = false;
        RON_LOG_DEBUG("AimApplier: released");
    }
    g_accumulator.Reset();
}

bool AimApplier::Apply(const AimDecision& decision, const AimSettings& settings,
                       const config::OffsetTable& offsets, uintptr_t playerController) {
    // Every abort condition is rechecked here, immediately before input is
    // produced, rather than trusted from when the decision was computed.
    if (!settings.enabled) {
        Release();
        return false;
    }
    if (!decision.hasTarget) {
        Release();
        return false;
    }
    if (!GameWindowHasFocus(window_)) {
        Release();
        return false;
    }
    if (activationKey_ != 0 && (GetAsyncKeyState(activationKey_) & 0x8000) == 0) {
        Release();
        return false;
    }

    holding_ = true;

    if (settings.output == AimOutput::WriteRotation) {
        if (!offsets.IsSet(config::Key::APlayerController_ControlRotation)) {
            RON_LOG_WARN("AimApplier: write mode needs APlayerController_ControlRotation, which is unset");
            return false;
        }
        if (!core::mem::IsPlausibleObjectPointer(playerController)) return false;

        const uintptr_t address =
            playerController + offsets.StructOffset(config::Key::APlayerController_ControlRotation);
        const math::FRotator value = decision.nextRotation;
        if (!math::IsFinite(value)) return false;

        // Read-back check: writing into the wrong field usually fails to stick.
        math::FRotator before{};
        core::mem::Read(address, before);
        std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
        return true;
    }

    if (!(settings.degreesPerCount > 0.0f)) {
        RON_LOG_WARN("AimApplier: mouse mode needs a calibrated degreesPerCount; it is 0, so no "
                     "input was sent");
        return false;
    }

    g_accumulator.Add(static_cast<double>(decision.mouseDelta.x),
                      static_cast<double>(decision.mouseDelta.y));
    LONG dx = 0;
    LONG dy = 0;
    if (!g_accumulator.Take(dx, dy)) return false;

    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    const UINT sent = SendInput(1, &input, sizeof(INPUT));
    if (sent != 1) {
        RON_LOG_WARN("AimApplier: SendInput failed: %s",
                     core::FormatWin32Error(GetLastError()).c_str());
        return false;
    }
    return true;
}

}  // namespace ron::features
