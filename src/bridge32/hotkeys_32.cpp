#include "bridge32/hotkeys_32.h"
#include "shared/logger.h"

#include <algorithm>
#include <cstdio>

namespace g2dlss::bridge32 {

bool HotkeyController::IsKeyPressedEdge(int vk, size_t slot) {
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool edge = down && !prevState_[slot];
    prevState_[slot] = down;
    return edge;
}

bool HotkeyController::Poll(HWND gameHwnd, uint32_t maxFgMultiplier, float edidMaxLuminanceNits, std::string& outToast) {
    outToast.clear();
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
    const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrlHeld  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool altHeld   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;

    // F5: Cycle DLSS Super Resolution mode; Shift+F5: Toggle DLSS Preset K (Transformer) <-> Preset E (CNN)
    if (IsKeyPressedEdge(static_cast<int>(hk.cycleDlssMode), 0)) {
        if (shiftHeld) {
            const bool isTransformer = (s.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetK) ||
                                        s.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetJ));
            s.dlssPreset = isTransformer
                ? static_cast<uint32_t>(ipc::DlssPreset::PresetE)
                : static_cast<uint32_t>(ipc::DlssPreset::PresetK);
            outToast = isTransformer ? "DLSS CNN (E)" : "DLSS TF (K)";
            G2_LOG_INFO("[Hotkey] DLSS Preset -> %s", ConfigManager::DlssPresetToString(static_cast<ipc::DlssPreset>(s.dlssPreset)));
        } else {
            s.dlssMode = (s.dlssMode + 1u) % static_cast<uint32_t>(ipc::DlssMode::Count);
            const char* name = ConfigManager::DlssModeToString(static_cast<ipc::DlssMode>(s.dlssMode));
            outToast = std::string("DLSS ") + name;
            G2_LOG_INFO("[Hotkey] DLSS Mode -> %s", name);
        }
        changed = true;
    }

    // F6: Cycle Native HDR Output Mode (SDR -> scRGB FP16 -> HDR10 PQ)
    if (IsKeyPressedEdge(static_cast<int>(hk.cycleHdrMode), 1)) {
        h.outputMode = (h.outputMode + 1u) % 3u;
        const char* name = ConfigManager::HdrOutputModeToString(static_cast<ipc::HdrOutputMode>(h.outputMode));
        outToast = name;
        G2_LOG_INFO("[Hotkey] HDR Output Mode -> %s", name);
        changed = true;
    }

    // F7: Cycle HDR Tone Mapper (ACES HDR <-> Neutral HDR)
    if (IsKeyPressedEdge(static_cast<int>(hk.cycleToneMapper), 2)) {
        h.toneMapper = (h.toneMapper + 1u) % 2u;
        const char* name = ConfigManager::HdrToneMapperToString(static_cast<ipc::HdrToneMapper>(h.toneMapper));
        outToast = name;
        G2_LOG_INFO("[Hotkey] HDR Tone Mapper -> %s", name);
        changed = true;
    }

    // F8: Pin / Auto-hide OSD (consistent with RDR2-DLSS-FG)
    if (IsKeyPressedEdge(static_cast<int>(hk.toggleOsdPin), 3)) {
        s.osdPinned = s.osdPinned ? 0u : 1u;
        outToast = s.osdPinned ? "Pinned" : "Auto-hide";
        G2_LOG_INFO("[Hotkey] OSD Pinned -> %u", s.osdPinned);
        changed = true;
    }

    // F9: Toggle DLSS Frame Generation (consistent with RDR2-DLSS-FG; auto-enables Reflex when FG turns On)
    if (IsKeyPressedEdge(static_cast<int>(hk.toggleFrameGen), 4)) {
        s.frameGenMode = (s.frameGenMode == static_cast<uint32_t>(ipc::FrameGenMode::Off))
            ? static_cast<uint32_t>(ipc::FrameGenMode::On)
            : static_cast<uint32_t>(ipc::FrameGenMode::Off);
        if (s.frameGenMode != 0 && s.reflexMode == static_cast<uint32_t>(ipc::ReflexMode::Off)) {
            s.reflexMode = static_cast<uint32_t>(ipc::ReflexMode::LowLatency);
        }
        outToast = (s.frameGenMode != 0) ? "FG ON" : "FG OFF";
        G2_LOG_INFO("[Hotkey] DLSS Frame Generation -> %s",
            ConfigManager::FrameGenModeToString(static_cast<ipc::FrameGenMode>(s.frameGenMode)));
        changed = true;
    }

    // F10: Cycle FG Multiplier 2x -> 6x (consistent with RDR2-DLSS-FG)
    if (IsKeyPressedEdge(static_cast<int>(hk.cycleFgMultiplier), 5)) {
        const uint32_t cap = std::max(2u, std::min(6u, maxFgMultiplier));
        s.frameGenMultiplier = (s.frameGenMultiplier >= cap) ? 2u : (s.frameGenMultiplier + 1u);
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "FG %ux", s.frameGenMultiplier);
        outToast = buf;
        G2_LOG_INFO("[Hotkey] DLSS FG Multiplier -> %ux", s.frameGenMultiplier);
        changed = true;
    }

    // Insert: Cycle NVIDIA Reflex mode (F11 is reserved by GD3D11's own AntTweakBar settings menu!)
    if (IsKeyPressedEdge(static_cast<int>(hk.cycleReflexMode), 6)) {
        s.reflexMode = (s.reflexMode + 1u) % 3u;
        const char* name = ConfigManager::ReflexModeToString(static_cast<ipc::ReflexMode>(s.reflexMode));
        outToast = std::string("Reflex ") + name;
        G2_LOG_INFO("[Hotkey] NVIDIA Reflex -> %s", name);
        changed = true;
    }

    // F12: Reload INI live (consistent with RDR2-DLSS-FG)
    if (IsKeyPressedEdge(static_cast<int>(hk.reloadConfig), 7)) {
        cfgMgr.Reload();
        outToast = "Reloaded";
        G2_LOG_INFO("[Hotkey] Reloaded G2NOTR_DLSS_OVERDRIVE.ini");
        return true;
    }

    // Ctrl + PageUp / PageDown: Live HDR Peak Luminance calibration (+/- 50 nits; starts from EDID peak if Auto)
    const float currentPeak = (h.peakLuminanceNits > 1.0f)
        ? h.peakLuminanceNits
        : (edidMaxLuminanceNits > 100.0f ? edidMaxLuminanceNits : 1000.0f);

    if (ctrlHeld && IsKeyPressedEdge(VK_PRIOR, 8)) {
        h.peakLuminanceNits = std::min(10000.0f, currentPeak + 50.0f);
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "Peak %.0f nits", h.peakLuminanceNits);
        outToast = buf;
        G2_LOG_INFO("[Hotkey] HDR Peak Luminance -> %.0f nits", h.peakLuminanceNits);
        changed = true;
    }
    if (ctrlHeld && IsKeyPressedEdge(VK_NEXT, 9)) {
        h.peakLuminanceNits = std::max(200.0f, currentPeak - 50.0f);
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "Peak %.0f nits", h.peakLuminanceNits);
        outToast = buf;
        G2_LOG_INFO("[Hotkey] HDR Peak Luminance -> %.0f nits", h.peakLuminanceNits);
        changed = true;
    }

    // Alt + PageUp / PageDown: Live HDR Paper White & UI Brightness calibration (+/- 10 nits)
    if (altHeld && IsKeyPressedEdge(VK_PRIOR, 10)) {
        h.paperWhiteNits = std::min(600.0f, h.paperWhiteNits + 10.0f);
        h.uiBrightnessNits = std::min(500.0f, h.uiBrightnessNits + 10.0f);
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "White %.0f nits", h.paperWhiteNits);
        outToast = buf;
        G2_LOG_INFO("[Hotkey] HDR PaperWhite=%.0f nits, UI=%.0f nits", h.paperWhiteNits, h.uiBrightnessNits);
        changed = true;
    }
    if (altHeld && IsKeyPressedEdge(VK_NEXT, 11)) {
        h.paperWhiteNits = std::max(80.0f, h.paperWhiteNits - 10.0f);
        h.uiBrightnessNits = std::max(60.0f, h.uiBrightnessNits - 10.0f);
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "White %.0f nits", h.paperWhiteNits);
        outToast = buf;
        G2_LOG_INFO("[Hotkey] HDR PaperWhite=%.0f nits, UI=%.0f nits", h.paperWhiteNits, h.uiBrightnessNits);
        changed = true;
    }

    if (changed) {
        cfgMgr.Save();
    }
    return changed;
}

} // namespace g2dlss::bridge32
