#pragma once

#include "shared/config.h"

#include <Windows.h>
#include <array>
#include <cstdint>
#include <string>

namespace g2dlss::bridge32 {

// Edge-triggered runtime hotkey polling (active only while Gothic 2 has focus).
// Layout is 100% consistent with RDR2-DLSS-FG (F8-F12) + extended Gothic 2 controls (F5-F7, PgUp/PgDn).
class HotkeyController {
public:
    // Returns true if settings changed (triggers config revision bump, toast, & INI save)
    bool Poll(HWND gameHwnd, uint32_t maxFgMultiplier, float edidMaxLuminanceNits, std::string& outToast);

private:
    bool IsKeyPressedEdge(int vk, size_t slot);

    std::array<bool, 16> prevState_{};
};

} // namespace g2dlss::bridge32
