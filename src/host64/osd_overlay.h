#pragma once

#include "shared/ipc_protocol.h"

#include <Windows.h>
#include <chrono>
#include <cstdint>

namespace g2dlss::host64 {

// Click-through, DPI-independent GDI+ per-pixel alpha OSD rendered in the
// top-right corner of Gothic 2's window (auto-hides unless pinned with F8).
class OsdOverlay {
public:
    ~OsdOverlay();

    bool Initialize();
    void AttachOwner(HWND presentHwnd);
    void Shutdown();

    void NotifySettingsChanged();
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
    void RenderToLayeredWindow(
        const ipc::ModSettingsBlock& settings,
        const ipc::TelemetryBlock& telemetry,
        uint32_t renderW,
        uint32_t renderH,
        uint32_t outputW,
        uint32_t outputH,
        BYTE alphaByte);

    ULONG_PTR gdiplusToken_ = 0;
    HWND osdHwnd_ = nullptr;
    std::chrono::steady_clock::time_point lastTriggerTime_{};
    std::chrono::steady_clock::time_point lastDrawTime_{};
    bool initialized_ = false;
};

} // namespace g2dlss::host64
