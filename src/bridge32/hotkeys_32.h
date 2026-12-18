#pragma once

#include "shared/config.h"

#include <Windows.h>
#include <array>
#include <cstdint>

namespace g2dlss::bridge32 {

// Edge-triggered runtime hotkey polling (active only while Gothic 2 has focus).
class HotkeyController {
public:
    // Returns true if settings changed (triggers config revision bump & INI save)
    bool Poll(HWND gameHwnd, uint32_t maxFgMultiplier);

private:
    bool IsKeyPressedEdge(int vk, size_t slot);

    std::array<bool, 16> prevState_{};
};

} // namespace g2dlss::bridge32
