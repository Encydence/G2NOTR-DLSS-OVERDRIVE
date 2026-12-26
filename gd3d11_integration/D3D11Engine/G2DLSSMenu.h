#pragma once

// ============================================================================
// G2NOTR-DLSS-OVERDRIVE Native Gothic 2 In-Game Menu ("Options -> DLSS Overdrive")
//
// Hooks ZenGin's native zCMenu / zCMenuItem classes directly in Gothic 2.6 (fix)
// so "DLSS Overdrive" appears natively inside Gothic 2's Options menu both from
// the Main Menu and from the In-Game ESC Pause Menu, with zero MENU.DAT or VDF
// conflicts (100% compatible with Steam Workshop mods, Widescreen Menu Patch,
// L'Hiver, Golden Gate, and all game languages).
// ============================================================================

class G2DLSSMenu {
public:
    // Call inside GD3D11 HookedFunctionInfo::InitHooks() (within DetourTransaction)
    static void InstallHooks();
};
