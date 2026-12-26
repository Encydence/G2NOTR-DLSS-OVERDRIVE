#include "shared/config.h"
#include "shared/logger.h"

#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>

namespace g2dlss {

namespace {

int ReadIniInt(const std::wstring& path, const wchar_t* sec, const wchar_t* key, int defVal) {
    return static_cast<int>(GetPrivateProfileIntW(sec, key, defVal, path.c_str()));
}

float ReadIniFloat(const std::wstring& path, const wchar_t* sec, const wchar_t* key, float defVal) {
    wchar_t buf[64]{};
    wchar_t defBuf[64]{};
    std::swprintf(defBuf, 64, L"%.4f", defVal);
    GetPrivateProfileStringW(sec, key, defBuf, buf, 64, path.c_str());
    return static_cast<float>(std::wcstod(buf, nullptr));
}

std::wstring ReadIniString(const std::wstring& path, const wchar_t* sec, const wchar_t* key, const wchar_t* defVal) {
    wchar_t buf[512]{};
    GetPrivateProfileStringW(sec, key, defVal, buf, 512, path.c_str());
    return std::wstring(buf);
}

void WriteIniInt(const std::wstring& path, const wchar_t* sec, const wchar_t* key, int val) {
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%d", val);
    WritePrivateProfileStringW(sec, key, buf, path.c_str());
}

void WriteIniFloat(const std::wstring& path, const wchar_t* sec, const wchar_t* key, float val) {
    wchar_t buf[64]{};
    std::swprintf(buf, 64, L"%.3f", val);
    WritePrivateProfileStringW(sec, key, buf, path.c_str());
}

} // namespace

ConfigManager& ConfigManager::Instance() {
    static ConfigManager instance;
    return instance;
}

bool ConfigManager::Load(const std::wstring& iniPath) {
    iniPath_ = iniPath;
    DWORD attr = GetFileAttributesW(iniPath_.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        G2_LOG_INFO("Config file not found; generating default G2NOTR_DLSS_OVERDRIVE.ini");
        Save();
        return true;
    }

    auto& s = config_.settings;
    auto& h = s.hdr;

    config_.enableStreamlineHost = ReadIniInt(iniPath_, L"General", L"EnableMod", 1) != 0;
    config_.verboseLogging = ReadIniInt(iniPath_, L"General", L"VerboseLogging", 0) != 0;
    config_.computeVelocityInBridge = ReadIniInt(iniPath_, L"General", L"ComputeCameraMotionVectors", 1) != 0;
    config_.streamlineDir = ReadIniString(iniPath_, L"General", L"StreamlineDirectory", L"streamline");
    config_.hostExecutable = ReadIniString(iniPath_, L"General", L"HostExecutable", L"G2_DLSS_Host64.exe");

    s.dlssMode = static_cast<uint32_t>(std::clamp(ReadIniInt(iniPath_, L"DLSS", L"Mode", 2), 0, 5));
    // Support selectable DLSS Transformer models: K (11, RTX 20/30), M (13, RTX 40/50 default), L (12, RTX 40/50)
    const int rawPreset = ReadIniInt(iniPath_, L"DLSS", L"Preset", static_cast<int>(ipc::DlssPreset::PresetM));
    if (rawPreset == static_cast<int>(ipc::DlssPreset::PresetK) ||
        rawPreset == static_cast<int>(ipc::DlssPreset::PresetL) ||
        rawPreset == static_cast<int>(ipc::DlssPreset::PresetM)) {
        s.dlssPreset = static_cast<uint32_t>(rawPreset);
    } else {
        s.dlssPreset = static_cast<uint32_t>(ipc::DlssPreset::PresetM);
    }
    s.dlssSharpness = std::clamp(ReadIniFloat(iniPath_, L"DLSS", L"Sharpness", 0.0f), 0.0f, 1.0f);
    s.dlssAutoExposure = ReadIniInt(iniPath_, L"DLSS", L"AutoExposure", 1) != 0 ? 1u : 0u;

    s.frameGenMode = static_cast<uint32_t>(std::clamp(ReadIniInt(iniPath_, L"FrameGeneration", L"Mode", 1), 0, 3));
    s.frameGenMultiplier = static_cast<uint32_t>(std::clamp(ReadIniInt(iniPath_, L"FrameGeneration", L"Multiplier", 2), 2, 6));

    s.reflexMode = static_cast<uint32_t>(std::clamp(ReadIniInt(iniPath_, L"Reflex", L"Mode", 2), 0, 2));
    s.reflexFpsLimit = static_cast<uint32_t>(std::clamp(ReadIniInt(iniPath_, L"Reflex", L"FpsLimit", 0), 0, 1000));

    s.vsyncEnabled = ReadIniInt(iniPath_, L"Display", L"VSync", 0) != 0 ? 1u : 0u;
    s.allowTearing = ReadIniInt(iniPath_, L"Display", L"AllowTearing", 1) != 0 ? 1u : 0u;
    s.osdEnabled = 0u;
    s.osdPinned = 0u;

    h.outputMode = static_cast<uint32_t>(std::clamp(ReadIniInt(iniPath_, L"HDR", L"OutputMode", 2), 0, 2));
    h.toneMapper = static_cast<uint32_t>(std::clamp(ReadIniInt(iniPath_, L"HDR", L"ToneMapper", 0), 0, 1));
    h.peakLuminanceNits = std::clamp(ReadIniFloat(iniPath_, L"HDR", L"PeakLuminanceNits", 1000.0f), 0.0f, 2000.0f);
    h.minLuminanceNits = std::clamp(ReadIniFloat(iniPath_, L"HDR", L"MinLuminanceNits", 0.001f), 0.0f, 1.0f);
    h.paperWhiteNits = std::clamp(ReadIniFloat(iniPath_, L"HDR", L"PaperWhiteNits", 200.0f), 0.0f, 2000.0f);
    h.uiBrightnessNits = std::clamp(ReadIniFloat(iniPath_, L"HDR", L"UIBrightnessNits", h.paperWhiteNits), 0.0f, 2000.0f);
    h.exposureBiasEV = std::clamp(ReadIniFloat(iniPath_, L"HDR", L"ExposureBiasEV", 0.0f), -3.0f, 3.0f);
    h.saturation = std::clamp(ReadIniFloat(iniPath_, L"HDR", L"Saturation", 1.08f), 0.5f, 1.5f);
    h.contrast = std::clamp(ReadIniFloat(iniPath_, L"HDR", L"Contrast", 1.04f), 0.5f, 1.5f);
    h.inputIsLinearHDR = ReadIniInt(iniPath_, L"HDR", L"InputIsLinearHDR", 1) != 0 ? 1u : 0u;
    h.enableAutoHdrExpand = ReadIniInt(iniPath_, L"HDR", L"EnableAutoHDRExpansion", 1) != 0 ? 1u : 0u;

    G2_LOG_INFO(
        "Config loaded: DLSS=%s(%s), FG=%s(%ux), Reflex=%s, HDR=%s(%s, Peak=%.0f nits, PaperWhite=%.0f, UI=%.0f)",
        DlssModeToString(static_cast<ipc::DlssMode>(s.dlssMode)),
        DlssPresetToString(static_cast<ipc::DlssPreset>(s.dlssPreset)),
        FrameGenModeToString(static_cast<ipc::FrameGenMode>(s.frameGenMode)),
        s.frameGenMultiplier,
        ReflexModeToString(static_cast<ipc::ReflexMode>(s.reflexMode)),
        HdrOutputModeToString(static_cast<ipc::HdrOutputMode>(h.outputMode)),
        HdrToneMapperToString(static_cast<ipc::HdrToneMapper>(h.toneMapper)),
        h.peakLuminanceNits,
        h.paperWhiteNits,
        h.uiBrightnessNits);
    return true;
}

bool ConfigManager::Save() const {
    if (iniPath_.empty()) {
        return false;
    }

    const auto& s = config_.settings;
    const auto& h = s.hdr;

    WriteIniInt(iniPath_, L"General", L"EnableMod", config_.enableStreamlineHost ? 1 : 0);
    WriteIniInt(iniPath_, L"General", L"VerboseLogging", config_.verboseLogging ? 1 : 0);
    WriteIniInt(iniPath_, L"General", L"ComputeCameraMotionVectors", config_.computeVelocityInBridge ? 1 : 0);
    WritePrivateProfileStringW(L"General", L"StreamlineDirectory", config_.streamlineDir.c_str(), iniPath_.c_str());
    WritePrivateProfileStringW(L"General", L"HostExecutable", config_.hostExecutable.c_str(), iniPath_.c_str());

    WriteIniInt(iniPath_, L"DLSS", L"Mode", static_cast<int>(s.dlssMode));
    WriteIniInt(iniPath_, L"DLSS", L"Preset", static_cast<int>(s.dlssPreset));
    WriteIniFloat(iniPath_, L"DLSS", L"Sharpness", s.dlssSharpness);
    WriteIniInt(iniPath_, L"DLSS", L"AutoExposure", static_cast<int>(s.dlssAutoExposure));

    WriteIniInt(iniPath_, L"FrameGeneration", L"Mode", static_cast<int>(s.frameGenMode));
    WriteIniInt(iniPath_, L"FrameGeneration", L"Multiplier", static_cast<int>(s.frameGenMultiplier));

    WriteIniInt(iniPath_, L"Reflex", L"Mode", static_cast<int>(s.reflexMode));
    WriteIniInt(iniPath_, L"Reflex", L"FpsLimit", static_cast<int>(s.reflexFpsLimit));

    WriteIniInt(iniPath_, L"Display", L"VSync", static_cast<int>(s.vsyncEnabled));
    WriteIniInt(iniPath_, L"Display", L"AllowTearing", static_cast<int>(s.allowTearing));
    WriteIniInt(iniPath_, L"OSD", L"Enabled", static_cast<int>(s.osdEnabled));
    WriteIniInt(iniPath_, L"OSD", L"Pinned", static_cast<int>(s.osdPinned));

    WriteIniInt(iniPath_, L"HDR", L"OutputMode", static_cast<int>(h.outputMode));
    WriteIniInt(iniPath_, L"HDR", L"ToneMapper", static_cast<int>(h.toneMapper));
    WriteIniFloat(iniPath_, L"HDR", L"PeakLuminanceNits", h.peakLuminanceNits);
    WriteIniFloat(iniPath_, L"HDR", L"MinLuminanceNits", h.minLuminanceNits);
    WriteIniFloat(iniPath_, L"HDR", L"PaperWhiteNits", h.paperWhiteNits);
    WriteIniFloat(iniPath_, L"HDR", L"UIBrightnessNits", h.uiBrightnessNits);
    WriteIniFloat(iniPath_, L"HDR", L"ExposureBiasEV", h.exposureBiasEV);
    WriteIniFloat(iniPath_, L"HDR", L"Saturation", h.saturation);
    WriteIniFloat(iniPath_, L"HDR", L"Contrast", h.contrast);
    WriteIniInt(iniPath_, L"HDR", L"InputIsLinearHDR", static_cast<int>(h.inputIsLinearHDR));
    WriteIniInt(iniPath_, L"HDR", L"EnableAutoHDRExpansion", static_cast<int>(h.enableAutoHdrExpand));
    return true;
}

bool ConfigManager::Reload() {
    if (iniPath_.empty()) {
        return false;
    }
    return Load(iniPath_);
}

const char* ConfigManager::DlssModeToString(ipc::DlssMode m) {
    switch (m) {
        case ipc::DlssMode::Off:              return "Off (Native)";
        case ipc::DlssMode::DLAA:             return "DLAA";
        case ipc::DlssMode::Quality:          return "Quality";
        case ipc::DlssMode::Balanced:         return "Balanced";
        case ipc::DlssMode::Performance:      return "Performance";
        case ipc::DlssMode::UltraPerformance: return "Ultra Perf";
        default:                              return "Unknown";
    }
}

const char* ConfigManager::DlssPresetToString(ipc::DlssPreset p) {
    switch (p) {
        case ipc::DlssPreset::Default: return "Default";
        case ipc::DlssPreset::PresetA: return "Preset A";
        case ipc::DlssPreset::PresetB: return "Preset B";
        case ipc::DlssPreset::PresetC: return "Preset C";
        case ipc::DlssPreset::PresetD: return "Preset D";
        case ipc::DlssPreset::PresetE: return "Preset E";
        case ipc::DlssPreset::PresetJ: return "Preset J (Transformer)";
        case ipc::DlssPreset::PresetK: return "Preset K (Transformer)";
        case ipc::DlssPreset::PresetL: return "Preset L (Transformer)";
        case ipc::DlssPreset::PresetM: return "Preset M (Transformer)";
        default:                       return "Custom";
    }
}

const char* ConfigManager::FrameGenModeToString(ipc::FrameGenMode m) {
    switch (m) {
        case ipc::FrameGenMode::Off:     return "Off";
        case ipc::FrameGenMode::On:      return "On";
        case ipc::FrameGenMode::Auto:    return "Auto";
        case ipc::FrameGenMode::Dynamic: return "Dynamic";
        default:                         return "Off";
    }
}

const char* ConfigManager::ReflexModeToString(ipc::ReflexMode m) {
    switch (m) {
        case ipc::ReflexMode::Off:             return "Off";
        case ipc::ReflexMode::LowLatency:      return "On";
        case ipc::ReflexMode::LowLatencyBoost: return "On + Boost";
        default:                               return "Off";
    }
}

const char* ConfigManager::HdrOutputModeToString(ipc::HdrOutputMode m) {
    switch (m) {
        case ipc::HdrOutputMode::Off_SDR:    return "SDR";
        case ipc::HdrOutputMode::scRGB_FP16: return "scRGB (FP16)";
        case ipc::HdrOutputMode::HDR10_PQ:   return "HDR10 (PQ)";
        default:                             return "SDR";
    }
}

const char* ConfigManager::HdrToneMapperToString(ipc::HdrToneMapper m) {
    switch (m) {
        case ipc::HdrToneMapper::AcesFilmicHDR: return "ACES HDR";
        case ipc::HdrToneMapper::NeutralHDR:    return "Neutral HDR";
        default:                                return "ACES HDR";
    }
}

} // namespace g2dlss
