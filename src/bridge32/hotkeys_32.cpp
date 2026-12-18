#include "bridge32/hotkeys_32.h"
#include "shared/logger.h"

#include <algorithm>

namespace g2dlss::bridge32 {

bool HotkeyController::IsKeyPressedEdge(int vk, size_t slot) {
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool edge = down && !prevState_[slot];
    prevState_[slot] = down;
    return edge;
}

bool HotkeyController::Poll(HWND gameHwnd, uint32_t maxFgMultiplier) {
    if (gameHwnd && GetForegroundWindow() != gameHwnd) {
        prevState_.fill(false);
        return false;
    }

    auto& cfgMgr = ConfigManager::Instance();
    auto& cfg = cfgMgr.Mutable();
    auto& s = cfg.settings;
    auto& h = s.hdr;
    const auto& hk = cfg.hotkeys;

    bool changed = false;

    // F5: Cycle DLSS Super Resolution mode
    if (IsKeyPressedEdge(static_cast<int>(hk.cycleDlssMode), 0)) {
        s.dlssMode = (s.dlssMode + 1u) % static_cast<uint32_t>(ipc::DlssMode::Count);
        G2_LOG_INFO("[Hotkey] DLSS Mode -> %s",
            ConfigManager::DlssModeToString(static_cast<ipc::DlssMode>(s.dlssMode)));
        changed = true;
    }

    // F6: Cycle Native HDR Output Mode (SDR -> scRGB FP16 -> HDR10 PQ)
    if (IsKeyPressedEdge(static_cast<int>(hk.cycleHdrMode), 1)) {
        h.outputMode = (h.outputMode + 1u) % 3u;
        G2_LOG_INFO("[Hotkey] HDR Output Mode -> %s",
            ConfigManager::HdrOutputModeToString(static_cast<ipc::HdrOutputMode>(h.outputMode)));
        changed = true;
    }

    // F7: Cycle HDR Tone Mapper
    if (IsKeyPressedEdge(static_cast<int>(hk.cycleToneMapper), 2)) {
        h.toneMapper = (h.toneMapper + 1u) % 4u;
        G2_LOG_INFO("[Hotkey] HDR Tone Mapper -> %s",
            ConfigManager::HdrToneMapperToString(static_cast<ipc::HdrToneMapper>(h.toneMapper)));
        changed = true;
    }

    // F8: Pin / Unpin OSD
    if (IsKeyPressedEdge(static_cast<int>(hk.toggleOsdPin), 3)) {
        s.osdPinned = s.osdPinned ? 0u : 1u;
        G2_LOG_INFO("[Hotkey] OSD Pinned -> %u", s.osdPinned);
        changed = true;
    }

    // F9: Toggle DLSS Frame Generation
    if (IsKeyPressedEdge(static_cast<int>(hk.toggleFrameGen), 4)) {
        s.frameGenMode = (s.frameGenMode == static_cast<uint32_t>(ipc::FrameGenMode::Off))
            ? static_cast<uint32_t>(ipc::FrameGenMode::On)
            : static_cast<uint32_t>(ipc::FrameGenMode::Off);
        G2_LOG_INFO("[Hotkey] DLSS Frame Generation -> %s",
            ConfigManager::FrameGenModeToString(static_cast<ipc::FrameGenMode>(s.frameGenMode)));
        changed = true;
    }

    // F10: Cycle FG Multiplier (2x -> 3x -> 4x ... up to GPU max)
    if (IsKeyPressedEdge(static_cast<int>(hk.cycleFgMultiplier), 5)) {
        const uint32_t cap = std::max(2u, std::min(6u, maxFgMultiplier));
        s.frameGenMultiplier = (s.frameGenMultiplier >= cap) ? 2u : (s.frameGenMultiplier + 1u);
        G2_LOG_INFO("[Hotkey] DLSS FG Multiplier -> %ux", s.frameGenMultiplier);
        changed = true;
    }

    // F11: Cycle NVIDIA Reflex mode (Skip if Ctrl is held, since Ctrl+F11 opens GD3D11 settings menu!)
    const bool ctrlHeld = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool altHeld  = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;

    if (!ctrlHeld && IsKeyPressedEdge(static_cast<int>(hk.cycleReflexMode), 6)) {
        s.reflexMode = (s.reflexMode + 1u) % 3u;
        G2_LOG_INFO("[Hotkey] NVIDIA Reflex -> %s",
            ConfigManager::ReflexModeToString(static_cast<ipc::ReflexMode>(s.reflexMode)));
        changed = true;
    }

    // F12: Reload INI
    if (IsKeyPressedEdge(static_cast<int>(hk.reloadConfig), 7)) {
        cfgMgr.Reload();
        G2_LOG_INFO("[Hotkey] Reloaded G2NOTR_DLSS_OVERDRIVE.ini");
        return true;
    }

    // Ctrl + PageUp / PageDown: Live HDR Peak Luminance calibration (+/- 50 nits)
    if (ctrlHeld && IsKeyPressedEdge(VK_PRIOR, 8)) {
        h.peakLuminanceNits = std::min(10000.0f, h.peakLuminanceNits + 50.0f);
        G2_LOG_INFO("[Hotkey] HDR Peak Luminance -> %.0f nits", h.peakLuminanceNits);
        changed = true;
    }
    if (ctrlHeld && IsKeyPressedEdge(VK_NEXT, 9)) {
        h.peakLuminanceNits = std::max(200.0f, h.peakLuminanceNits - 50.0f);
        G2_LOG_INFO("[Hotkey] HDR Peak Luminance -> %.0f nits", h.peakLuminanceNits);
        changed = true;
    }

    // Alt + PageUp / PageDown: Live HDR Paper White & UI Brightness calibration (+/- 10 nits)
    if (altHeld && IsKeyPressedEdge(VK_PRIOR, 10)) {
        h.paperWhiteNits = std::min(600.0f, h.paperWhiteNits + 10.0f);
        h.uiBrightnessNits = std::min(500.0f, h.uiBrightnessNits + 10.0f);
        G2_LOG_INFO("[Hotkey] HDR PaperWhite=%.0f nits, UI=%.0f nits", h.paperWhiteNits, h.uiBrightnessNits);
        changed = true;
    }
    if (altHeld && IsKeyPressedEdge(VK_NEXT, 11)) {
        h.paperWhiteNits = std::max(80.0f, h.paperWhiteNits - 10.0f);
        h.uiBrightnessNits = std::max(60.0f, h.uiBrightnessNits - 10.0f);
        G2_LOG_INFO("[Hotkey] HDR PaperWhite=%.0f nits, UI=%.0f nits", h.paperWhiteNits, h.uiBrightnessNits);
        changed = true;
    }

    if (changed) {
        cfgMgr.Save();
    }
    return changed;
}

} // namespace g2dlss::bridge32
