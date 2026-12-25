#pragma once

#include "shared/ipc_protocol.h"

#include <string>
#include <cstdint>

namespace g2dlss {

struct HotkeyConfig {
    uint32_t toggleOsdPin      = 0x77; // VK_F8
    uint32_t cycleDlssMode     = 0x74; // VK_F5
    uint32_t cycleHdrMode      = 0x75; // VK_F6
    uint32_t cycleToneMapper   = 0x76; // VK_F7
    uint32_t toggleFrameGen    = 0x78; // VK_F9
    uint32_t cycleFgMultiplier = 0x79; // VK_F10
    uint32_t cycleReflexMode   = 0x2D; // VK_INSERT (avoids GD3D11 F11 settings menu!)
    uint32_t reloadConfig      = 0x7B; // VK_F12
};

struct ModConfig {
    ipc::ModSettingsBlock settings{};
    HotkeyConfig hotkeys{};
    bool verboseLogging = false;
    bool enableStreamlineHost = true;
    bool computeVelocityInBridge = true;
    std::wstring streamlineDir = L"streamline";
    std::wstring hostExecutable = L"G2_DLSS_Host64.exe";
};

class ConfigManager {
public:
    static ConfigManager& Instance();

    bool Load(const std::wstring& iniPath);
    bool Save() const;
    bool Reload();

    const ModConfig& Get() const { return config_; }
    ModConfig& Mutable() { return config_; }
    const std::wstring& GetIniPath() const { return iniPath_; }

    static const char* DlssModeToString(ipc::DlssMode m);
    static const char* DlssPresetToString(ipc::DlssPreset p);
    static const char* FrameGenModeToString(ipc::FrameGenMode m);
    static const char* ReflexModeToString(ipc::ReflexMode m);
    static const char* HdrOutputModeToString(ipc::HdrOutputMode m);
    static const char* HdrToneMapperToString(ipc::HdrToneMapper m);

private:
    ConfigManager() = default;

    std::wstring iniPath_;
    ModConfig config_{};
};

} // namespace g2dlss
