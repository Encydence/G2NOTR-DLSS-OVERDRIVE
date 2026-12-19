#pragma once

#include "shared/ipc_protocol.h"

#include <Windows.h>
#include <chrono>
#include <cstdint>
#include <string>

namespace g2dlss::host64 {

// Sleek monochrome glass OSD card matching RDR2-DLSS-FG's exact visual design:
// matte charcoal rounded card, soft shadow, 1px hairline border, UnitPixel 4K
// auto-scaling, smooth fade-in/out, monochrome status pill badges, and header toasts.
class OsdOverlay {
public:
    ~OsdOverlay();

    bool Initialize();
    void AttachOwner(HWND presentHwnd);
    void Shutdown();

    void NotifySettingsChanged(const char* toastUtf8 = nullptr);
    void Update(
        HWND anchorHwnd,
        const ipc::ModSettingsBlock& settings,
        const ipc::TelemetryBlock& telemetry,
        uint32_t renderW,
        uint32_t renderH,
        uint32_t outputW,
        uint32_t outputH,
        bool gameFocused);

private:
    void RenderMonochromeCard(
        int x,
        int y,
        int width,
        int height,
        float scale,
        const ipc::ModSettingsBlock& settings,
        const ipc::TelemetryBlock& telemetry,
        uint32_t renderW,
        uint32_t renderH,
        uint32_t outputW,
        uint32_t outputH,
        bool showToast,
        BYTE globalAlpha);

    ULONG_PTR gdiplusToken_ = 0;
    HWND osdHwnd_ = nullptr;
    bool initialized_ = false;
    bool windowShown_ = false;

    float currentAlpha_ = 0.0f;
    std::string toastText_;
    std::chrono::steady_clock::time_point lastTick_{};
    std::chrono::steady_clock::time_point visibleUntil_{};
    std::chrono::steady_clock::time_point toastUntil_{};
    std::chrono::steady_clock::time_point lastDrawTime_{};
    bool dirty_ = true;
};

} // namespace g2dlss::host64
