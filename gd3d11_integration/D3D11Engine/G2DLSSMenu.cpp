#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "G2DLSSMenu.h"
#include "G2DLSSIntegration.h"
#include "g2_dlss_api.h"
#include "Detours/detours.h"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

namespace {

// ============================================================================
// Verified Gothic 2: Night of the Raven (v2.6 fix) ZenGin Menu ABI
// All addresses & struct offsets verified directly against Gothic2.exe (2.6).
// ============================================================================
constexpr uintptr_t kAddr_OperatorNew              = 0x00565F50;
constexpr uintptr_t kAddr_OperatorNewArray         = 0x00565F70;
constexpr uintptr_t kAddr_OperatorDeleteArray      = 0x00565F80;
constexpr uintptr_t kAddr_zSTRING_CtorEmpty        = 0x00402AF0;
constexpr uintptr_t kAddr_zSTRING_CtorCStr         = 0x004010C0;
constexpr uintptr_t kAddr_zSTRING_Dtor             = 0x00401160;
constexpr uintptr_t kAddr_zSTRING_AssignCStr       = 0x004CFAF0;
constexpr uintptr_t kAddr_zSTRING_Clear            = 0x0059D010;

constexpr uintptr_t kAddr_zCMenu_SetByScript       = 0x004DB320;
constexpr uintptr_t kAddr_zCMenu_HandleEvent       = 0x004DBB70;
constexpr uintptr_t kAddr_zCMenu_ScreenInit        = 0x004DCDE0;

constexpr uintptr_t kAddr_zCMenuItem_Release       = 0x0047D620;
constexpr uintptr_t kAddr_zCMenuItem_GetByName     = 0x004DE5F0;
constexpr uintptr_t kAddr_zCMenuItem_Create        = 0x004DE7C0;
constexpr uintptr_t kAddr_zCMenuItem_SetByScript   = 0x004DF790;
constexpr uintptr_t kAddr_zCMenuItem_InitView      = 0x004E0280;

constexpr uintptr_t kAddr_zCMenuItemText_Ctor      = 0x004E26D0;
constexpr uintptr_t kAddr_zCMenuItemText_SetText   = 0x004E34F0;

constexpr uintptr_t kAddr_zCMenuItemSlider_Ctor    = 0x004E3810;
constexpr uintptr_t kAddr_zCMenuItemSlider_Toggle  = 0x004E38D0;
constexpr uintptr_t kAddr_zCMenuItemSlider_SetVal  = 0x004E3F70;

constexpr uintptr_t kAddr_zCMenuItemChoice_Ctor    = 0x004E4000;
constexpr uintptr_t kAddr_zCMenuItemChoice_Toggle  = 0x004E4080;
constexpr uintptr_t kAddr_zCMenuItemChoice_Resize  = 0x004E4B30;
constexpr uintptr_t kAddr_zCMenuItemChoice_Draw    = 0x004E4C00;

constexpr uintptr_t kAddr_zCView_SetFont           = 0x007A9920;

constexpr size_t kSizeof_zCMenuItemText   = 0x434;
constexpr size_t kSizeof_zCMenuItemSlider = 0x41C;
constexpr size_t kSizeof_zCMenuItemChoice = 0x418;

// zCMenu field offsets (sizeof = 0xCC4)
constexpr size_t kMenuOff_ItemID          = 0x058; // zSTRING itemID[150]
constexpr size_t kMenuOff_Name            = 0xC28; // zSTRING name
constexpr size_t kMenuOff_MainSel         = 0xC40; // int m_mainSel
constexpr size_t kMenuOff_ListItems       = 0xCB8; // zCArray<zCMenuItem*> m_listItems
constexpr int    kMenuMaxItems            = 150;

// zCMenuItem field offsets (sizeof = 0x408)
constexpr size_t kItemOff_FontName        = 0x100; // zSTRING
constexpr size_t kItemOff_Text0           = 0x114; // zSTRING[10] (m_parText[0] = label)
constexpr size_t kItemOff_Text1           = 0x128; // zSTRING     (m_parText[1] = bottom description hint)
constexpr size_t kItemOff_BackPic         = 0x1DC; // zSTRING
constexpr size_t kItemOff_AlphaMode       = 0x1F0; // zSTRING
constexpr size_t kItemOff_Alpha           = 0x204; // int
constexpr size_t kItemOff_Type            = 0x208; // int
constexpr size_t kItemOff_OnSelAction0    = 0x20C; // int[5]
constexpr size_t kItemOff_OnSelActionS0   = 0x220; // zSTRING[5]
constexpr size_t kItemOff_OnChgSetOpt     = 0x284; // zSTRING
constexpr size_t kItemOff_OnChgSetOptSec  = 0x298; // zSTRING
constexpr size_t kItemOff_OnEventAction0  = 0x2AC; // int[10]
constexpr size_t kItemOff_PosX            = 0x2D4; // int
constexpr size_t kItemOff_PosY            = 0x2D8; // int
constexpr size_t kItemOff_DimX            = 0x2DC; // int
constexpr size_t kItemOff_DimY            = 0x2E0; // int
constexpr size_t kItemOff_ItemFlags       = 0x2E8; // int
constexpr size_t kItemOff_UserFloat0      = 0x2F4; // float[4]
constexpr size_t kItemOff_UserString0     = 0x304; // zSTRING[4]
constexpr size_t kItemOff_HideIfOptSec    = 0x35C; // zSTRING
constexpr size_t kItemOff_HideIfOpt       = 0x370; // zSTRING
constexpr size_t kItemOff_RefCtr          = 0x388; // int
constexpr size_t kItemOff_InnerWindow     = 0x38C; // zCView* m_pInnerWindow
constexpr size_t kItemOff_Font            = 0x390; // zCFont* m_pFont
constexpr size_t kItemOff_FontHi          = 0x394; // zCFont* m_pFontHi
constexpr size_t kItemOff_FontSel         = 0x398; // zCFont* m_pFontSel
constexpr size_t kItemOff_FontDis         = 0x39C; // zCFont* m_pFontDis
constexpr size_t kItemOff_Id              = 0x3BC; // zSTRING

// Subclass field offsets
constexpr size_t kTextOff_Mode            = 0x408; // int m_mode (0 = singleline, 1 = enum, 2 = multiline)
constexpr size_t kChoiceOff_Option        = 0x40C; // int option
constexpr size_t kChoiceOff_OptionStart   = 0x410; // int optionStart
constexpr size_t kSliderOff_SlideStep     = 0x40C; // int slideStep
constexpr size_t kSliderOff_Value         = 0x410; // float sliderValue

// ZenGin menu enums
constexpr int kMenuItemType_Text          = 1;
constexpr int kMenuItemType_Slider        = 2;
constexpr int kMenuItemType_ChoiceBox     = 5;

constexpr int kSelAction_Back             = 1;
constexpr int kSelAction_StartMenu        = 2;
constexpr int kSelAction_StartItem        = 3;

constexpr int kFlag_Chromakeyed           = 1;
constexpr int kFlag_Transparent           = 2;
constexpr int kFlag_Selectable            = 4;
constexpr int kFlag_TxtCenter             = 16;
constexpr int kFlag_Disabled              = 32;
constexpr int kFlag_EffectsNext           = 128;

constexpr float kMaxNits                  = 2000.0f;
constexpr float kSliderSteps              = 80.0f; // 2000 / 80 = 25 nits per step

// Minimal ZenGin zSTRING wrapper (exact 20-byte layout matching Gothic2.exe)
struct G2ZString {
    uint8_t raw[20];

    G2ZString() {
        reinterpret_cast<void(__thiscall*)(G2ZString*)>(kAddr_zSTRING_CtorEmpty)(this);
    }
    explicit G2ZString(const char* s) {
        reinterpret_cast<void(__thiscall*)(G2ZString*, const char*)>(kAddr_zSTRING_CtorCStr)(this, s ? s : "");
    }
    ~G2ZString() {
        reinterpret_cast<void(__thiscall*)(G2ZString*)>(kAddr_zSTRING_Dtor)(this);
    }
    G2ZString(const G2ZString&) = delete;
    G2ZString& operator=(const G2ZString&) = delete;

    const char* CStr() const {
        const char* ptr = *reinterpret_cast<const char* const*>(raw + 0x08);
        return ptr ? ptr : "";
    }
    void Assign(const char* s) {
        reinterpret_cast<G2ZString&(__thiscall*)(G2ZString*, const char*)>(kAddr_zSTRING_AssignCStr)(this, s ? s : "");
    }
    void Clear() {
        reinterpret_cast<void(__thiscall*)(G2ZString*)>(kAddr_zSTRING_Clear)(this);
    }
};

static_assert(sizeof(G2ZString) == 20, "ZenGin zSTRING must be exactly 20 bytes");

template <typename T>
T& FieldAt(void* obj, size_t offset) {
    return *reinterpret_cast<T*>(static_cast<uint8_t*>(obj) + offset);
}

G2ZString& StrFieldAt(void* obj, size_t offset) {
    return *reinterpret_cast<G2ZString*>(static_cast<uint8_t*>(obj) + offset);
}

bool EqualsNoCase(const char* a, const char* b) {
    return a && b && (_stricmp(a, b) == 0);
}

bool StartsWithNoCase(const char* s, const char* prefix) {
    if (!s || !prefix) return false;
    return _strnicmp(s, prefix, std::strlen(prefix)) == 0;
}

void* G2Alloc(size_t bytes) {
    return reinterpret_cast<void*(__cdecl*)(size_t)>(kAddr_OperatorNew)(bytes);
}

void* G2AllocArray(size_t bytes) {
    return reinterpret_cast<void*(__cdecl*)(size_t)>(kAddr_OperatorNewArray)(bytes);
}

void G2FreeArray(void* ptr) {
    if (ptr) {
        reinterpret_cast<void(__cdecl*)(void*)>(kAddr_OperatorDeleteArray)(ptr);
    }
}

void G2ReleaseItem(void* item) {
    if (item) {
        reinterpret_cast<void(__thiscall*)(void*)>(kAddr_zCMenuItem_Release)(item);
    }
}

// Exact ZenGin zCArray<void*> layout (12 bytes: array, numAlloc, numInArray)
struct G2ZPtrArray {
    void** array;
    int    numAlloc;
    int    numInArray;
};

static_assert(sizeof(G2ZPtrArray) == 12, "ZenGin zCArray must be exactly 12 bytes");

void G2PtrArrayEnsureCap(G2ZPtrArray& arr, int needed) {
    if (needed <= arr.numAlloc) {
        return;
    }
    int newAlloc = (arr.numAlloc < 16) ? (arr.numAlloc + 16) : (arr.numAlloc + arr.numAlloc / 2);
    if (newAlloc < needed) {
        newAlloc = needed;
    }
    void** newBuf = static_cast<void**>(G2AllocArray(static_cast<size_t>(newAlloc) * sizeof(void*)));
    if (!newBuf) {
        return;
    }
    for (int i = 0; i < arr.numInArray; ++i) {
        newBuf[i] = arr.array[i];
    }
    G2FreeArray(arr.array);
    arr.array = newBuf;
    arr.numAlloc = newAlloc;
}

void G2PtrArrayInsertAt(G2ZPtrArray& arr, int idx, void* val) {
    if (!val) return;
    if (idx < 0) idx = 0;
    if (idx > arr.numInArray) idx = arr.numInArray;
    G2PtrArrayEnsureCap(arr, arr.numInArray + 1);
    if (!arr.array || arr.numInArray + 1 > arr.numAlloc) {
        return;
    }
    for (int i = arr.numInArray; i > idx; --i) {
        arr.array[i] = arr.array[i - 1];
    }
    arr.array[idx] = val;
    ++arr.numInArray;
}

void G2PtrArrayPushBack(G2ZPtrArray& arr, void* val) {
    G2PtrArrayInsertAt(arr, arr.numInArray, val);
}

std::string ToUpperAscii(const char* s) {
    std::string out;
    if (!s) return out;
    out.reserve(std::strlen(s));
    for (; *s; ++s) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(*s))));
    }
    return out;
}

// Local exact registry for all MENUITEM_OPT_DLSS / MENUITEM_DLSS_* items.
// ZenGin's zCMenuItem::GetByName binary-searches a sorted zCArraySort<zCMenuItem*>,
// which misses items whose id was reassigned after SetByScript(templateName).
std::unordered_map<std::string, void*> g_ourMenuItems;

void* G2FindOurItem(const char* name) {
    if (!name || !name[0]) return nullptr;
    auto it = g_ourMenuItems.find(ToUpperAscii(name));
    return (it != g_ourMenuItems.end()) ? it->second : nullptr;
}

void G2RegisterOurItem(const char* name, void* item) {
    if (!name || !name[0] || !item) return;
    // Hold 1 stable reference so our menu items never dangle across menu reopens
    ++FieldAt<int>(item, kItemOff_RefCtr);
    g_ourMenuItems[ToUpperAscii(name)] = item;
}

void* G2GetItemByName(const char* name) {
    if (void* ours = G2FindOurItem(name)) {
        return ours;
    }
    G2ZString zs(name);
    return reinterpret_cast<void*(__cdecl*)(const G2ZString&)>(kAddr_zCMenuItem_GetByName)(zs);
}

void G2InitViewAndMenuItem(void* item) {
    reinterpret_cast<void(__thiscall*)(void*)>(kAddr_zCMenuItem_InitView)(item);
    // Virtual slot 12 (offset +0x30): virtual void InitMenuItem()
    void** vtbl = *reinterpret_cast<void***>(item);
    reinterpret_cast<void(__thiscall*)(void*)>(vtbl[12])(item);
}

void G2SetDisabled(void* item, bool disabled, bool redraw) {
    if (!item) return;
    // IMPORTANT: Do NOT call ZenGin's zCMenuItem::SetIsDisabled (0x004E1DE0)!
    // Gothic 2.6 has a Piranha Bytes bug in 0x004E1DE0 (`and dword ptr [ecx+0x2E8], 0x20`)
    // that ignores its parameter and wipes IT_SELECTABLE, IT_TXT_CENTER, and IT_EFFECTS_NEXT!
    int& flags = FieldAt<int>(item, kItemOff_ItemFlags);
    if (disabled) {
        flags |= kFlag_Disabled;
    } else {
        flags &= ~kFlag_Disabled;
    }
    if (redraw) {
        // Virtual slot 23 (+0x5C): zCMenuItem::DrawFront()
        void** vtbl = *reinterpret_cast<void***>(item);
        reinterpret_cast<void(__thiscall*)(void*)>(vtbl[23])(item);
    }
}

void G2SetText(void* item, const char* txt, bool drawNow) {
    if (!item) return;
    // Update BOTH m_parText[0] AND m_listLines[0] via virtual zCMenuItem::SetText(const zSTRING&, int, int)
    // (vtable slot 17 = offset +0x44: works for BOTH zCMenuItemText and zCMenuItemChoice!)
    StrFieldAt(item, kItemOff_Text0).Assign(txt);
    G2ZString zs(txt);
    void** vtbl = *reinterpret_cast<void***>(item);
    reinterpret_cast<void(__thiscall*)(void*, const G2ZString&, int, int)>(vtbl[17])(
        item, zs, 0, drawNow ? 1 : 0);
}

void G2SetSliderValue(void* sliderItem, float normVal) {
    if (!sliderItem) return;
    normVal = std::clamp(normVal, 0.0f, 1.0f);
    reinterpret_cast<void(__thiscall*)(void*, float)>(kAddr_zCMenuItemSlider_SetVal)(sliderItem, normVal);
}

void G2RefreshChoiceVisual(void* choiceItem, int optionIdx, bool redraw) {
    if (!choiceItem) return;
    // optionStart (0x410) is the LOWER BOUND of selectable options in ToggleValue — ALWAYS 0!
    FieldAt<int>(choiceItem, kChoiceOff_Option) = optionIdx;
    FieldAt<int>(choiceItem, kChoiceOff_OptionStart) = 0;
    if (redraw) {
        reinterpret_cast<void(__thiscall*)(void*)>(kAddr_zCMenuItemChoice_Resize)(choiceItem);
        reinterpret_cast<void(__thiscall*)(void*)>(kAddr_zCMenuItemChoice_Draw)(choiceItem);
    }
}

// ============================================================================
// Menu Item IDs for "Options -> DLSS Overdrive"
// ============================================================================
constexpr const char* kMenuName_Options        = "MENU_OPTIONS";
constexpr const char* kMenuName_Dlss           = "MENU_OPT_DLSS";
constexpr const char* kItemId_OptDlss          = "MENUITEM_OPT_DLSS";

constexpr const char* kDlssMenuItemIds[] = {
    "MENUITEM_DLSS_HEADLINE",
    "MENUITEM_DLSS_ENABLE",
    "MENUITEM_DLSS_ENABLE_CHOICE",
    "MENUITEM_DLSS_PRESET",
    "MENUITEM_DLSS_PRESET_CHOICE",
    "MENUITEM_DLSS_MODEL",
    "MENUITEM_DLSS_MODEL_CHOICE",
    "MENUITEM_DLSS_FG",
    "MENUITEM_DLSS_FG_CHOICE",
    "MENUITEM_DLSS_FGMULT",
    "MENUITEM_DLSS_FGMULT_CHOICE",
    "MENUITEM_DLSS_REFLEX",
    "MENUITEM_DLSS_REFLEX_CHOICE",
    "MENUITEM_DLSS_HDR",
    "MENUITEM_DLSS_HDR_CHOICE",
    "MENUITEM_DLSS_PEAK",
    "MENUITEM_DLSS_PEAK_SLIDER",
    "MENUITEM_DLSS_PEAK_VAL",
    "MENUITEM_DLSS_BRIGHT",
    "MENUITEM_DLSS_BRIGHT_SLIDER",
    "MENUITEM_DLSS_BRIGHT_VAL",
    "MENUITEM_DLSS_CSPACE",
    "MENUITEM_DLSS_CSPACE_CHOICE",
    "MENUITEM_DLSS_TONEMAP",
    "MENUITEM_DLSS_TONEMAP_CHOICE",
    "MENUITEM_DLSS_BACK"
};

// Virtual 8192x8192 layout coordinates for MENU_OPT_DLSS (11 setting rows + Title + Back)
constexpr int kRowStartY = 1400;
constexpr int kRowStepY  = 475;
constexpr int kLabelX    = 200;
constexpr int kLabelW    = 5050;
constexpr int kLabelH    = 410;
constexpr int kCtrlX     = 5300;
constexpr int kChoiceW   = 2600;
constexpr int kChoiceH   = 340;
constexpr int kSliderW   = 1480;
constexpr int kSliderH   = 285;
constexpr int kValX      = 6860;
constexpr int kValW      = 1040;
constexpr int kValH      = 280;

int RowY(int rowIndex) {
    return kRowStartY + rowIndex * kRowStepY;
}

std::string BuildFgModeOptionsString(uint32_t maxMult) {
    maxMult = std::clamp(maxMult, 2u, 6u);
    std::string out = "2x";
    for (uint32_t m = 3; m <= maxMult; ++m) {
        out += "|";
        out += std::to_string(m);
        out += "x";
    }
    return out;
}

std::string FormatNitsText(float nits) {
    char buf[32]{};
    const int rounded = static_cast<int>(std::lround(std::clamp(nits, 0.0f, kMaxNits)));
    std::snprintf(buf, sizeof(buf), "%d nits", rounded);
    return std::string(buf);
}

// ============================================================================
// Live State Sync between Native Gothic 2 Menu Controls <-> Bridge32
// ============================================================================
bool g_syncingMenu = false;

G2DLSS_MenuSettings LoadCurrentSettings() {
    G2DLSS_MenuSettings s{};
    if (!G2DLSSIntegration::Instance().GetMenuSettings(s)) {
        // Fallback defaults if bridge hasn't connected yet
        s.dlssEnabled        = 1;
        s.dlssPresetMode     = 2; // Quality
        s.dlssModel          = 1; // M (DLSS 4.5)
        s.fgEnabled          = 1;
        s.fgMultiplier       = 2;
        s.reflexMode         = 2; // On+Boost
        s.hdrEnabled         = 1;
        s.peakBrightnessNits = 1000.0f;
        s.gameBrightnessNits = 200.0f;
        s.hdrColorSpace      = 0; // HDR10 (PQ)
        s.hdrToneMapper      = 0; // ACES HDR
        s.maxFgMultiplier    = 6;
        s.dlssSupported      = 1;
        s.fgSupported        = 1;
        s.hdrSupported       = 1;
        s.edidPeakNits       = 1000.0f;
    }
    return s;
}

void SyncAllDlssMenuItems(bool redrawVisuals) {
    g_syncingMenu = true;
    const G2DLSS_MenuSettings s = LoadCurrentSettings();

    // 1. DLSS Upscaling (Off/On)
    if (void* c = G2GetItemByName("MENUITEM_DLSS_ENABLE_CHOICE")) {
        G2RefreshChoiceVisual(c, s.dlssEnabled ? 1 : 0, redrawVisuals);
    }

    // 2. Upscaling Preset (DLAA/Quality/Balanced/Performance/Ultra Performance)
    if (void* c = G2GetItemByName("MENUITEM_DLSS_PRESET_CHOICE")) {
        const int idx = std::clamp(static_cast<int>(s.dlssPresetMode) - 1, 0, 4);
        G2RefreshChoiceVisual(c, idx, redrawVisuals);
    }
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_PRESET"), !s.dlssEnabled, redrawVisuals);
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_PRESET_CHOICE"), !s.dlssEnabled, redrawVisuals);

    // 3. Upscaling Model (K / M / L)
    if (void* c = G2GetItemByName("MENUITEM_DLSS_MODEL_CHOICE")) {
        const int idx = std::clamp(static_cast<int>(s.dlssModel), 0, 2);
        G2RefreshChoiceVisual(c, idx, redrawVisuals);
    }
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_MODEL"), !s.dlssEnabled, redrawVisuals);
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_MODEL_CHOICE"), !s.dlssEnabled, redrawVisuals);

    // 3. DLSS Frame Generation (Off/On)
    if (void* c = G2GetItemByName("MENUITEM_DLSS_FG_CHOICE")) {
        G2RefreshChoiceVisual(c, s.fgEnabled ? 1 : 0, redrawVisuals);
    }

    // 4. Frame Generation Mode (2x..6x clamped to GPU max)
    if (void* c = G2GetItemByName("MENUITEM_DLSS_FGMULT_CHOICE")) {
        const uint32_t maxMult = std::clamp(s.maxFgMultiplier, 2u, 6u);
        const std::string opts = BuildFgModeOptionsString(maxMult);
        G2SetText(c, opts.c_str(), false);
        const int idx = std::clamp(static_cast<int>(s.fgMultiplier) - 2, 0, static_cast<int>(maxMult) - 2);
        G2RefreshChoiceVisual(c, idx, redrawVisuals);
    }
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_FGMULT"), !s.fgEnabled, redrawVisuals);
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_FGMULT_CHOICE"), !s.fgEnabled, redrawVisuals);

    // 5. NVIDIA Reflex:
    //    - When FG = On:  "On|On+Boost" (cannot select Off!)
    //    - When FG = Off: "Off|On|On+Boost"
    if (void* c = G2GetItemByName("MENUITEM_DLSS_REFLEX_CHOICE")) {
        if (s.fgEnabled) {
            G2SetText(c, "On|On+Boost", false);
            const int idx = (s.reflexMode >= 2u) ? 1 : 0;
            G2RefreshChoiceVisual(c, idx, redrawVisuals);
        } else {
            G2SetText(c, "Off|On|On+Boost", false);
            const int idx = std::clamp(static_cast<int>(s.reflexMode), 0, 2);
            G2RefreshChoiceVisual(c, idx, redrawVisuals);
        }
    }

    // 6. HDR (Off/On)
    if (void* c = G2GetItemByName("MENUITEM_DLSS_HDR_CHOICE")) {
        G2RefreshChoiceVisual(c, s.hdrEnabled ? 1 : 0, redrawVisuals);
    }

    // 7. Peak Brightness (0..2000 nits slider + readout)
    if (void* sl = G2GetItemByName("MENUITEM_DLSS_PEAK_SLIDER")) {
        G2SetSliderValue(sl, std::clamp(s.peakBrightnessNits / kMaxNits, 0.0f, 1.0f));
    }
    if (void* v = G2GetItemByName("MENUITEM_DLSS_PEAK_VAL")) {
        const std::string txt = FormatNitsText(s.peakBrightnessNits);
        G2SetText(v, txt.c_str(), redrawVisuals);
    }
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_PEAK"), !s.hdrEnabled, redrawVisuals);
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_PEAK_SLIDER"), !s.hdrEnabled, redrawVisuals);
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_PEAK_VAL"), !s.hdrEnabled, redrawVisuals);

    // 8. Game Brightness (0..2000 nits slider + readout)
    if (void* sl = G2GetItemByName("MENUITEM_DLSS_BRIGHT_SLIDER")) {
        G2SetSliderValue(sl, std::clamp(s.gameBrightnessNits / kMaxNits, 0.0f, 1.0f));
    }
    if (void* v = G2GetItemByName("MENUITEM_DLSS_BRIGHT_VAL")) {
        const std::string txt = FormatNitsText(s.gameBrightnessNits);
        G2SetText(v, txt.c_str(), redrawVisuals);
    }
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_BRIGHT"), !s.hdrEnabled, redrawVisuals);
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_BRIGHT_SLIDER"), !s.hdrEnabled, redrawVisuals);
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_BRIGHT_VAL"), !s.hdrEnabled, redrawVisuals);

    // 9. Color Space (HDR10 (PQ) / scRGB)
    if (void* c = G2GetItemByName("MENUITEM_DLSS_CSPACE_CHOICE")) {
        G2RefreshChoiceVisual(c, (s.hdrColorSpace == 1u) ? 1 : 0, redrawVisuals);
    }
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_CSPACE"), !s.hdrEnabled, redrawVisuals);
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_CSPACE_CHOICE"), !s.hdrEnabled, redrawVisuals);

    // 10. Tonemapping (ACES HDR / Neutral HDR)
    if (void* c = G2GetItemByName("MENUITEM_DLSS_TONEMAP_CHOICE")) {
        G2RefreshChoiceVisual(c, (s.hdrToneMapper == 1u) ? 1 : 0, redrawVisuals);
    }
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_TONEMAP"), !s.hdrEnabled, redrawVisuals);
    G2SetDisabled(G2GetItemByName("MENUITEM_DLSS_TONEMAP_CHOICE"), !s.hdrEnabled, redrawVisuals);

    g_syncingMenu = false;
}

void OnDlssChoiceChanged(void* choiceItem) {
    if (g_syncingMenu || !choiceItem) return;
    const char* id = StrFieldAt(choiceItem, kItemOff_Id).CStr();
    if (!StartsWithNoCase(id, "MENUITEM_DLSS_")) return;

    G2DLSS_MenuSettings s = LoadCurrentSettings();
    const int opt = FieldAt<int>(choiceItem, kChoiceOff_Option);

    if (EqualsNoCase(id, "MENUITEM_DLSS_ENABLE_CHOICE")) {
        s.dlssEnabled = (opt != 0) ? 1u : 0u;
    } else if (EqualsNoCase(id, "MENUITEM_DLSS_PRESET_CHOICE")) {
        s.dlssPresetMode = static_cast<uint32_t>(std::clamp(opt, 0, 4) + 1);
    } else if (EqualsNoCase(id, "MENUITEM_DLSS_MODEL_CHOICE")) {
        s.dlssModel = static_cast<uint32_t>(std::clamp(opt, 0, 2));
    } else if (EqualsNoCase(id, "MENUITEM_DLSS_FG_CHOICE")) {
        s.fgEnabled = (opt != 0) ? 1u : 0u;
        if (s.fgEnabled && s.reflexMode == 0u) {
            s.reflexMode = 1u; // Force Reflex On when FG turns On
        }
    } else if (EqualsNoCase(id, "MENUITEM_DLSS_FGMULT_CHOICE")) {
        const uint32_t maxMult = std::clamp(s.maxFgMultiplier, 2u, 6u);
        s.fgMultiplier = std::clamp(static_cast<uint32_t>(opt + 2), 2u, maxMult);
    } else if (EqualsNoCase(id, "MENUITEM_DLSS_REFLEX_CHOICE")) {
        if (s.fgEnabled) {
            // 0 = On, 1 = On+Boost
            s.reflexMode = (opt >= 1) ? 2u : 1u;
        } else {
            // 0 = Off, 1 = On, 2 = On+Boost
            s.reflexMode = static_cast<uint32_t>(std::clamp(opt, 0, 2));
        }
    } else if (EqualsNoCase(id, "MENUITEM_DLSS_HDR_CHOICE")) {
        s.hdrEnabled = (opt != 0) ? 1u : 0u;
    } else if (EqualsNoCase(id, "MENUITEM_DLSS_CSPACE_CHOICE")) {
        s.hdrColorSpace = (opt != 0) ? 1u : 0u;
    } else if (EqualsNoCase(id, "MENUITEM_DLSS_TONEMAP_CHOICE")) {
        s.hdrToneMapper = (opt != 0) ? 1u : 0u;
    } else {
        return;
    }

    G2DLSSIntegration::Instance().ApplyMenuSettings(s);
    SyncAllDlssMenuItems(true);
}

void OnDlssSliderChanged(void* sliderItem) {
    if (g_syncingMenu || !sliderItem) return;
    const char* id = StrFieldAt(sliderItem, kItemOff_Id).CStr();
    if (!StartsWithNoCase(id, "MENUITEM_DLSS_")) return;

    G2DLSS_MenuSettings s = LoadCurrentSettings();
    const float norm = std::clamp(FieldAt<float>(sliderItem, kSliderOff_Value), 0.0f, 1.0f);
    // Snap cleanly to 25-nit increments across [0..2000]
    const float nits = std::clamp(std::round(norm * kSliderSteps) * (kMaxNits / kSliderSteps), 0.0f, kMaxNits);

    if (EqualsNoCase(id, "MENUITEM_DLSS_PEAK_SLIDER")) {
        s.peakBrightnessNits = nits;
        G2DLSSIntegration::Instance().ApplyMenuSettings(s);
        if (void* v = G2GetItemByName("MENUITEM_DLSS_PEAK_VAL")) {
            const std::string txt = FormatNitsText(nits);
            G2SetText(v, txt.c_str(), true);
        }
    } else if (EqualsNoCase(id, "MENUITEM_DLSS_BRIGHT_SLIDER")) {
        s.gameBrightnessNits = nits;
        G2DLSSIntegration::Instance().ApplyMenuSettings(s);
        if (void* v = G2GetItemByName("MENUITEM_DLSS_BRIGHT_VAL")) {
            const std::string txt = FormatNitsText(nits);
            G2SetText(v, txt.c_str(), true);
        }
    }
}

// ============================================================================
// Native ZenGin Item Factory Helpers
// Calls ZenGin's native zCMenuItem::SetByScript(templateName) FIRST so Gothic 2
// loads authentic m_pFont / m_pFontHi / m_pFontSel / m_pFontDis, backTex
// (menu_choice_back.tga / menu_slider_back.tga), alphaBlendFunc, and startScale!
// ============================================================================
void ApplyScriptTemplateAndReset(void* item, const char* id, const char* templateScriptItem) {
    G2ZString zTpl(templateScriptItem);
    reinterpret_cast<void(__thiscall*)(void*, G2ZString&)>(kAddr_zCMenuItem_SetByScript)(item, zTpl);

    // Restore our own item ID and strip any Gothic.ini option bindings / callbacks from the template
    StrFieldAt(item, kItemOff_Id).Assign(id);
    StrFieldAt(item, kItemOff_OnChgSetOpt).Clear();
    StrFieldAt(item, kItemOff_OnChgSetOptSec).Clear();
    StrFieldAt(item, kItemOff_HideIfOptSec).Clear();
    StrFieldAt(item, kItemOff_HideIfOpt).Clear();
    for (int i = 0; i < 5; ++i) {
        FieldAt<int>(item, kItemOff_OnSelAction0 + i * sizeof(int)) = 0;
        StrFieldAt(item, kItemOff_OnSelActionS0 + i * sizeof(G2ZString)).Clear();
    }
    for (int i = 0; i < 10; ++i) {
        FieldAt<int>(item, kItemOff_OnEventAction0 + i * sizeof(int)) = 0;
        StrFieldAt(item, kItemOff_Text0 + i * sizeof(G2ZString)).Clear();
    }
}

void G2ApplySmallFont(void* item) {
    if (!item) return;
    // Inherit Gothic 2's authentic 10pt value font (font_old_10_white.tga) from our Choice box
    // without pulling in ChoiceBox's backPic border texture!
    void* fontSrc = G2GetItemByName("MENUITEM_DLSS_ENABLE_CHOICE");
    if (!fontSrc) fontSrc = G2GetItemByName("MENUITEM_GAME_SUB_TITLES_CHOICE");

    const char* smallFontName = "FONT_OLD_10_WHITE.TGA";
    if (fontSrc) {
        const char* srcName = StrFieldAt(fontSrc, kItemOff_FontName).CStr();
        if (srcName && srcName[0]) {
            smallFontName = srcName;
        }
        FieldAt<void*>(item, kItemOff_Font)    = FieldAt<void*>(fontSrc, kItemOff_Font);
        FieldAt<void*>(item, kItemOff_FontHi)  = FieldAt<void*>(fontSrc, kItemOff_FontHi);
        FieldAt<void*>(item, kItemOff_FontSel) = FieldAt<void*>(fontSrc, kItemOff_FontSel);
        FieldAt<void*>(item, kItemOff_FontDis) = FieldAt<void*>(fontSrc, kItemOff_FontDis);
    }

    StrFieldAt(item, kItemOff_FontName).Assign(smallFontName);
    G2ZString zFont(smallFontName);
    reinterpret_cast<void(__thiscall*)(void*, const G2ZString&)>(kAddr_zCView_SetFont)(item, zFont);
    if (void* inner = FieldAt<void*>(item, kItemOff_InnerWindow)) {
        reinterpret_cast<void(__thiscall*)(void*, const G2ZString&)>(kAddr_zCView_SetFont)(inner, zFont);
    }
}

void* CreateTextItem(
    const char* id,
    const char* templateItem,
    const char* text,
    int x, int y, int w, int h,
    int flags,
    int selAction = 0,
    const char* selActionStr = "",
    const char* infoHint = "",
    bool useSmallFont = false) {
    void* mem = G2Alloc(kSizeof_zCMenuItemText);
    if (!mem) return nullptr;
    G2ZString zId(id);
    reinterpret_cast<void(__thiscall*)(void*, const G2ZString&)>(kAddr_zCMenuItemText_Ctor)(mem, zId);

    ApplyScriptTemplateAndReset(mem, id, templateItem);

    FieldAt<int>(mem, kItemOff_Type)      = kMenuItemType_Text;
    FieldAt<int>(mem, kItemOff_PosX)      = x;
    FieldAt<int>(mem, kItemOff_PosY)      = y;
    FieldAt<int>(mem, kItemOff_DimX)      = w;
    FieldAt<int>(mem, kItemOff_DimY)      = h;
    FieldAt<int>(mem, kItemOff_ItemFlags) = flags;
    if (selAction != 0) {
        FieldAt<int>(mem, kItemOff_OnSelAction0) = selAction;
        if (selActionStr && selActionStr[0]) {
            StrFieldAt(mem, kItemOff_OnSelActionS0).Assign(selActionStr);
        }
    }
    if (infoHint && infoHint[0]) {
        StrFieldAt(mem, kItemOff_Text1).Assign(infoHint);
    }
    if (useSmallFont) {
        G2ApplySmallFont(mem);
    }

    // Populate BOTH m_parText[0] AND m_listLines[0] before InitView/InitMenuItem!
    G2SetText(mem, text, false);
    G2InitViewAndMenuItem(mem);
    // Ensure single-line text mode (0) so SetText() always replaces the string verbatim
    // rather than treating the input as an enum index into m_fullText.
    FieldAt<int>(mem, kTextOff_Mode) = 0;
    if (useSmallFont) {
        G2ApplySmallFont(mem);
    }
    // Re-apply SetText after InitMenuItem so zCMenuItemText::m_fullText / m_listLines reflect our string
    G2SetText(mem, text, false);
    return mem;
}

void* CreateChoiceItem(const char* id, const char* optionsPipeSep, int rowIndex) {
    void* mem = G2Alloc(kSizeof_zCMenuItemChoice);
    if (!mem) return nullptr;
    G2ZString zId(id);
    reinterpret_cast<void(__thiscall*)(void*, const G2ZString&)>(kAddr_zCMenuItemChoice_Ctor)(mem, zId);

    ApplyScriptTemplateAndReset(mem, id, "MENUITEM_GAME_SUB_TITLES_CHOICE");

    FieldAt<int>(mem, kItemOff_Type)      = kMenuItemType_ChoiceBox;
    FieldAt<int>(mem, kItemOff_PosX)      = kCtrlX;
    FieldAt<int>(mem, kItemOff_PosY)      = RowY(rowIndex) + 25;
    FieldAt<int>(mem, kItemOff_DimX)      = kChoiceW;
    FieldAt<int>(mem, kItemOff_DimY)      = kChoiceH;
    FieldAt<int>(mem, kItemOff_ItemFlags) = kFlag_Chromakeyed | kFlag_Transparent | kFlag_TxtCenter;

    G2SetText(mem, optionsPipeSep, false);
    G2InitViewAndMenuItem(mem);
    return mem;
}

void* CreateSliderItem(const char* id, int rowIndex) {
    void* mem = G2Alloc(kSizeof_zCMenuItemSlider);
    if (!mem) return nullptr;
    G2ZString zId(id);
    reinterpret_cast<void(__thiscall*)(void*, const G2ZString&)>(kAddr_zCMenuItemSlider_Ctor)(mem, zId);

    ApplyScriptTemplateAndReset(mem, id, "MENUITEM_GRA_MODEL_DETAIL_SLIDER");

    FieldAt<int>(mem, kItemOff_Type)         = kMenuItemType_Slider;
    FieldAt<int>(mem, kItemOff_PosX)         = kCtrlX;
    FieldAt<int>(mem, kItemOff_PosY)         = RowY(rowIndex) + 50;
    FieldAt<int>(mem, kItemOff_DimX)         = kSliderW;
    FieldAt<int>(mem, kItemOff_DimY)         = kSliderH;
    FieldAt<int>(mem, kItemOff_ItemFlags)    = kFlag_Chromakeyed | kFlag_Transparent;
    FieldAt<float>(mem, kItemOff_UserFloat0) = kSliderSteps;
    StrFieldAt(mem, kItemOff_UserString0).Assign("menu_slider_pos.tga");

    G2InitViewAndMenuItem(mem);
    return mem;
}

void* CreateOptDlssEntry(void* optionsMenu) {
    // Match exact Gothic 2 "Options" menu item styling & dynamic vertical position
    // by inspecting every existing item already built in MENU_OPTIONS->m_listItems!
    void* styleRef = G2GetItemByName("MENUITEM_OPT_CONTROLS");
    if (!styleRef) styleRef = G2GetItemByName("MENUITEM_OPT_VIDEO");
    if (!styleRef) styleRef = G2GetItemByName("MENUITEM_OPT_GAME");

    const int posX  = styleRef ? FieldAt<int>(styleRef, kItemOff_PosX)      : 0;
    const int dimX  = styleRef ? FieldAt<int>(styleRef, kItemOff_DimX)      : 8192;
    const int dimY  = styleRef ? FieldAt<int>(styleRef, kItemOff_DimY)      : 550;
    const int flags = styleRef ? FieldAt<int>(styleRef, kItemOff_ItemFlags)
                               : (kFlag_Chromakeyed | kFlag_Transparent | kFlag_Selectable | kFlag_TxtCenter);

    int lowestBottomY = 5800;
    void* backItem = G2GetItemByName("MENUITEM_OPT_BACK");

    if (optionsMenu) {
        const auto& list = FieldAt<G2ZPtrArray>(optionsMenu, kMenuOff_ListItems);
        bool foundAny = false;
        for (int i = 0; i < list.numInArray; ++i) {
            void* it = list.array ? list.array[i] : nullptr;
            if (!it) continue;
            const char* itId = StrFieldAt(it, kItemOff_Id).CStr();
            if (EqualsNoCase(itId, "MENUITEM_OPT_BACK")) {
                backItem = it;
                continue;
            }
            if (EqualsNoCase(itId, "MENUITEM_OPT_HEADING") || EqualsNoCase(itId, "MENUITEM_OPT_HEADLINE")) {
                continue;
            }
            const int iy = FieldAt<int>(it, kItemOff_PosY);
            const int ih = std::max(250, FieldAt<int>(it, kItemOff_DimY));
            const int bottom = iy + ih;
            if (!foundAny || bottom > lowestBottomY) {
                lowestBottomY = bottom;
                foundAny = true;
            }
        }
    }

    // Place cleanly centered between "[ Ust. wlasne ]" and "Wroc"
    int posY = lowestBottomY + 50;
    if (backItem) {
        const int backY = FieldAt<int>(backItem, kItemOff_PosY);
        const int neededBackY = posY + std::min(dimY, 520) + 90;
        if (backY < neededBackY) {
            const int newBackY = std::min(7250, neededBackY);
            FieldAt<int>(backItem, kItemOff_PosY) = newBackY;
            reinterpret_cast<void(__thiscall*)(void*)>(kAddr_zCMenuItem_InitView)(backItem);
            if (posY > newBackY - 520) {
                posY = newBackY - 520;
            }
        }
    }

    return CreateTextItem(
        kItemId_OptDlss,
        "MENUITEM_OPT_CONTROLS",
        "DLSS Overdrive",
        posX, posY, dimX, dimY,
        flags | kFlag_Selectable,
        kSelAction_StartMenu,
        kMenuName_Dlss,
        "DLSS 4.5, Frame Generation, NVIDIA Reflex & Native HDR");
}

void* CreateDlssSubmenuItem(const char* id) {
    const int labelFlags = kFlag_Chromakeyed | kFlag_Transparent | kFlag_Selectable | kFlag_EffectsNext;
    const int valFlags   = kFlag_Chromakeyed | kFlag_Transparent;
    const char* tplLbl   = "MENUITEM_GRA_MODEL_DETAIL"; // native 10pt white/gold option label
    const char* tplHead  = "MENUITEM_OPT_HEADING";      // native 20pt title
    const char* tplBack  = "MENUITEM_OPT_BACK";         // native 20pt back button

    if (EqualsNoCase(id, "MENUITEM_DLSS_HEADLINE")) {
        return CreateTextItem(id, tplHead, "DLSS OVERDRIVE", 0, 580, 8192, 700,
            kFlag_Chromakeyed | kFlag_Transparent | kFlag_TxtCenter);
    }

    // Row 0: DLSS Upscaling (On/Off)
    // Note: No SEL_ACTION_STARTITEM on choice/slider labels — Left/Right toggles directly via
    // IT_EFFECTS_NEXT, and Enter/Click toggles choices cleanly in Hook_zCMenu_HandleEvent!
    if (EqualsNoCase(id, "MENUITEM_DLSS_ENABLE")) {
        return CreateTextItem(id, tplLbl, "DLSS Upscaling", kLabelX, RowY(0), kLabelW, kLabelH,
            labelFlags, 0, "",
            "NVIDIA DLSS Super Resolution & DLAA");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_ENABLE_CHOICE")) {
        return CreateChoiceItem(id, "Off|On", 0);
    }

    // Row 1: Upscaling Preset (DLAA/Quality/Balanced/Performance/Ultra Performance)
    if (EqualsNoCase(id, "MENUITEM_DLSS_PRESET")) {
        return CreateTextItem(id, tplLbl, "Upscaling Preset", kLabelX, RowY(1), kLabelW, kLabelH,
            labelFlags, 0, "",
            "Internal render resolution preset for DLSS");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_PRESET_CHOICE")) {
        return CreateChoiceItem(id, "DLAA|Quality|Balanced|Performance|Ultra Performance", 1);
    }

    // Row 2: Upscaling Model (K / M / L)
    if (EqualsNoCase(id, "MENUITEM_DLSS_MODEL")) {
        return CreateTextItem(id, tplLbl, "Upscaling Model", kLabelX, RowY(2), kLabelW, kLabelH,
            labelFlags, 0, "",
            "DLSS Transformer model: K (RTX 20/30) or M / L (RTX 40/50)");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_MODEL_CHOICE")) {
        return CreateChoiceItem(id, "K|M|L", 2);
    }

    // Row 3: DLSS Frame Generation (On/Off)
    if (EqualsNoCase(id, "MENUITEM_DLSS_FG")) {
        return CreateTextItem(id, tplLbl, "DLSS Frame Generation", kLabelX, RowY(3), kLabelW, kLabelH,
            labelFlags, 0, "",
            "AI Frame Generation & Multi-Frame Generation");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_FG_CHOICE")) {
        return CreateChoiceItem(id, "Off|On", 3);
    }

    // Row 4: Frame Generation Mode (2x/3x/4x/5x/6x)
    if (EqualsNoCase(id, "MENUITEM_DLSS_FGMULT")) {
        return CreateTextItem(id, tplLbl, "Frame Generation Mode", kLabelX, RowY(4), kLabelW, kLabelH,
            labelFlags, 0, "",
            "Frame Generation multiplier (up to 6x on RTX 50)");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_FGMULT_CHOICE")) {
        const G2DLSS_MenuSettings s = LoadCurrentSettings();
        const std::string opts = BuildFgModeOptionsString(s.maxFgMultiplier);
        return CreateChoiceItem(id, opts.c_str(), 4);
    }

    // Row 5: NVIDIA Reflex (On/On+Boost if FG On; Off/On/On+Boost if FG Off)
    if (EqualsNoCase(id, "MENUITEM_DLSS_REFLEX")) {
        return CreateTextItem(id, tplLbl, "NVIDIA Reflex", kLabelX, RowY(5), kLabelW, kLabelH,
            labelFlags, 0, "",
            "Low Latency mode (required when Frame Generation is On)");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_REFLEX_CHOICE")) {
        const G2DLSS_MenuSettings s = LoadCurrentSettings();
        return CreateChoiceItem(id, s.fgEnabled ? "On|On+Boost" : "Off|On|On+Boost", 5);
    }

    // Row 6: HDR (On/Off)
    if (EqualsNoCase(id, "MENUITEM_DLSS_HDR")) {
        return CreateTextItem(id, tplLbl, "HDR", kLabelX, RowY(6), kLabelW, kLabelH,
            labelFlags, 0, "",
            "Native High Dynamic Range display output");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_HDR_CHOICE")) {
        return CreateChoiceItem(id, "Off|On", 6);
    }

    // Row 7: Peak Brightness (slider 0..2000 nits, default 1000)
    if (EqualsNoCase(id, "MENUITEM_DLSS_PEAK")) {
        return CreateTextItem(id, tplLbl, "Peak Brightness", kLabelX, RowY(7), kLabelW, kLabelH,
            labelFlags, 0, "",
            "Display peak HDR luminance (0 - 2000 nits)");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_PEAK_SLIDER")) {
        return CreateSliderItem(id, 7);
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_PEAK_VAL")) {
        return CreateTextItem(id, tplLbl, "1000 nits", kValX, RowY(7) + 90, kValW, kValH,
            valFlags, 0, "", "", true);
    }

    // Row 8: Game Brightness (slider 0..2000 nits, default 200)
    if (EqualsNoCase(id, "MENUITEM_DLSS_BRIGHT")) {
        return CreateTextItem(id, tplLbl, "Game Brightness", kLabelX, RowY(8), kLabelW, kLabelH,
            labelFlags, 0, "",
            "HDR Paper White & UI brightness (0 - 2000 nits)");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_BRIGHT_SLIDER")) {
        return CreateSliderItem(id, 8);
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_BRIGHT_VAL")) {
        return CreateTextItem(id, tplLbl, "200 nits", kValX, RowY(8) + 90, kValW, kValH,
            valFlags, 0, "", "", true);
    }

    // Row 9: Color Space (HDR10 (PQ)/scRGB)
    if (EqualsNoCase(id, "MENUITEM_DLSS_CSPACE")) {
        return CreateTextItem(id, tplLbl, "Color Space", kLabelX, RowY(9), kLabelW, kLabelH,
            labelFlags, 0, "",
            "HDR10 PQ (Rec.2020, recommended for FG) or scRGB FP16");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_CSPACE_CHOICE")) {
        return CreateChoiceItem(id, "HDR10 (PQ)|scRGB", 9);
    }

    // Row 10: Tonemapping (ACES HDR/Neutral HDR)
    if (EqualsNoCase(id, "MENUITEM_DLSS_TONEMAP")) {
        return CreateTextItem(id, tplLbl, "Tonemapping", kLabelX, RowY(10), kLabelW, kLabelH,
            labelFlags, 0, "",
            "ACES HDR (filmic AP1) or Neutral HDR (hue-preserving)");
    }
    if (EqualsNoCase(id, "MENUITEM_DLSS_TONEMAP_CHOICE")) {
        return CreateChoiceItem(id, "ACES HDR|Neutral HDR", 10);
    }

    // Back button (automatically inherits localized Polish/English/German text from MENUITEM_OPT_BACK)
    if (EqualsNoCase(id, "MENUITEM_DLSS_BACK")) {
        const char* backLabel = "Back";
        if (void* refBack = G2GetItemByName("MENUITEM_OPT_BACK")) {
            const char* loc = StrFieldAt(refBack, kItemOff_Text0).CStr();
            if (loc && loc[0]) backLabel = loc;
        }
        return CreateTextItem(id, tplBack, backLabel, 1000, 6880, 6192, 550,
            kFlag_Chromakeyed | kFlag_Transparent | kFlag_Selectable | kFlag_TxtCenter,
            kSelAction_Back, "");
    }

    return nullptr;
}

// ============================================================================
// Detours Hooks
// ============================================================================
using PFN_Menu_SetByScript = void(__thiscall*)(void*, const G2ZString&);
using PFN_Menu_HandleEvent = int(__thiscall*)(void*, int);
using PFN_Menu_ScreenInit  = void(__thiscall*)(void*);
using PFN_Item_Create      = void*(__cdecl*)(const G2ZString&);
using PFN_Choice_Toggle    = int(__thiscall*)(void*, int, int);
using PFN_Slider_Toggle    = int(__thiscall*)(void*, int, int);

PFN_Menu_SetByScript g_origMenuSetByScript = reinterpret_cast<PFN_Menu_SetByScript>(kAddr_zCMenu_SetByScript);
PFN_Menu_HandleEvent g_origMenuHandleEvent = reinterpret_cast<PFN_Menu_HandleEvent>(kAddr_zCMenu_HandleEvent);
PFN_Menu_ScreenInit  g_origMenuScreenInit  = reinterpret_cast<PFN_Menu_ScreenInit>(kAddr_zCMenu_ScreenInit);
PFN_Item_Create      g_origItemCreate      = reinterpret_cast<PFN_Item_Create>(kAddr_zCMenuItem_Create);
PFN_Choice_Toggle    g_origChoiceToggle    = reinterpret_cast<PFN_Choice_Toggle>(kAddr_zCMenuItemChoice_Toggle);
PFN_Slider_Toggle    g_origSliderToggle    = reinterpret_cast<PFN_Slider_Toggle>(kAddr_zCMenuItemSlider_Toggle);

void* __cdecl Hook_zCMenuItem_Create(const G2ZString& name);

void* g_activeOptionsMenuForCreate = nullptr;

void EnsureOptDlssInMenu(void* menu) {
    if (!menu) return;
    auto& list = FieldAt<G2ZPtrArray>(menu, kMenuOff_ListItems);

    int backListIdx = -1;
    for (int i = 0; i < list.numInArray; ++i) {
        void* it = list.array ? list.array[i] : nullptr;
        if (!it) continue;
        const char* itId = StrFieldAt(it, kItemOff_Id).CStr();
        if (EqualsNoCase(itId, kItemId_OptDlss)) {
            return;
        }
        if (EqualsNoCase(itId, "MENUITEM_OPT_BACK")) {
            backListIdx = i;
        }
    }

    g_activeOptionsMenuForCreate = menu;
    G2ZString zOptId(kItemId_OptDlss);
    void* dlssEntry = Hook_zCMenuItem_Create(zOptId);
    g_activeOptionsMenuForCreate = nullptr;

    if (dlssEntry) {
        const int insertListIdx = (backListIdx >= 0) ? backListIdx : list.numInArray;
        G2PtrArrayInsertAt(list, insertListIdx, dlssEntry);

        auto* items = reinterpret_cast<G2ZString*>(static_cast<uint8_t*>(menu) + kMenuOff_ItemID);
        int lastNonEmpty = -1;
        int backStrIdx = -1;
        for (int i = 0; i < kMenuMaxItems; ++i) {
            const char* s = items[i].CStr();
            if (s && s[0]) {
                if (EqualsNoCase(s, "MENUITEM_OPT_BACK")) backStrIdx = i;
                lastNonEmpty = i;
            }
        }
        if (lastNonEmpty < kMenuMaxItems - 1) {
            const int insertStrIdx = (backStrIdx >= 0) ? backStrIdx : (lastNonEmpty + 1);
            for (int i = lastNonEmpty + 1; i > insertStrIdx; --i) {
                items[i].Assign(items[i - 1].CStr());
            }
            items[insertStrIdx].Assign(kItemId_OptDlss);
        }
    }
}

void __fastcall Hook_zCMenu_SetByScript(void* self, void* /*edx*/, const G2ZString& name) {
    const char* menuName = name.CStr();

    if (EqualsNoCase(menuName, kMenuName_Dlss)) {
        // Inherit authentic Gothic 2 background, dimensions, music, and mod patches from MENU_OPT_VIDEO
        G2ZString videoTemplate("MENU_OPT_VIDEO");
        g_origMenuSetByScript(self, videoTemplate);
        StrFieldAt(self, kMenuOff_Name).Assign(kMenuName_Dlss);

        // Release template items created by MENU_OPT_VIDEO inside zCMenu::SetByScript
        auto& list = FieldAt<G2ZPtrArray>(self, kMenuOff_ListItems);
        for (int i = 0; i < list.numInArray; ++i) {
            if (list.array && list.array[i]) {
                G2ReleaseItem(list.array[i]);
            }
        }
        list.numInArray = 0;

        // Replace itemID[] AND m_listItems with our 10 DLSS Overdrive settings + Headline + Back!
        // (ZenGin creates m_listItems INSIDE SetByScript, NOT inside ScreenInit!)
        auto* items = reinterpret_cast<G2ZString*>(static_cast<uint8_t*>(self) + kMenuOff_ItemID);
        for (int i = 0; i < kMenuMaxItems; ++i) {
            items[i].Clear();
        }
        const int count = static_cast<int>(sizeof(kDlssMenuItemIds) / sizeof(kDlssMenuItemIds[0]));
        for (int i = 0; i < count && i < kMenuMaxItems; ++i) {
            items[i].Assign(kDlssMenuItemIds[i]);
            G2ZString zId(kDlssMenuItemIds[i]);
            if (void* it = Hook_zCMenuItem_Create(zId)) {
                G2PtrArrayPushBack(list, it);
            }
        }
        return;
    }

    g_origMenuSetByScript(self, name);

    if (EqualsNoCase(menuName, kMenuName_Options)) {
        EnsureOptDlssInMenu(self);
    }
}

int __fastcall Hook_zCMenu_HandleEvent(void* self, void* /*edx*/, int key) {
    if (self && EqualsNoCase(StrFieldAt(self, kMenuOff_Name).CStr(), kMenuName_Dlss)) {
        // ZenGin key codes: 0x1C=KEY_RETURN, 0x9C=KEY_NUMPADENTER, 0x20C=MOUSE_BUTTONLEFT,
        // 0xCB=KEY_LEFT, 0xCD=KEY_RIGHT
        const bool isActivate = (key == 0x1C || key == 0x9C || key == 0x20C);
        const bool isLeft     = (key == 0xCB);
        const bool isRight    = (key == 0xCD);

        if (isActivate || isLeft || isRight) {
            const int sel = FieldAt<int>(self, kMenuOff_MainSel);
            const auto& list = FieldAt<G2ZPtrArray>(self, kMenuOff_ListItems);
            if (sel >= 0 && sel < list.numInArray && list.array && list.array[sel]) {
                void* activeItem = list.array[sel];
                const int activeFlags = FieldAt<int>(activeItem, kItemOff_ItemFlags);
                if ((activeFlags & kFlag_EffectsNext) && (sel + 1) < list.numInArray && list.array[sel + 1]) {
                    void* nextItem = list.array[sel + 1];
                    const int nextType = FieldAt<int>(nextItem, kItemOff_Type);
                    if (nextType == kMenuItemType_ChoiceBox) {
                        // Cycle smoothly with wrap-around on Left/Right AND Enter/Left-Click
                        const int step = isLeft ? -1 : 1;
                        void** vtbl = *reinterpret_cast<void***>(nextItem);
                        reinterpret_cast<int(__thiscall*)(void*, int, int)>(vtbl[13])(nextItem, step, 1);
                        return 1;
                    }
                    if (nextType == kMenuItemType_Slider && isActivate) {
                        // Sliders adjust directly via Left/Right arrows (no dead modal loop on Enter/Click)
                        return 1;
                    }
                }
            }
        }
    }
    return g_origMenuHandleEvent(self, key);
}

void __fastcall Hook_zCMenu_ScreenInit(void* self, void* /*edx*/) {
    const char* menuName = StrFieldAt(self, kMenuOff_Name).CStr();
    if (EqualsNoCase(menuName, kMenuName_Options)) {
        EnsureOptDlssInMenu(self);
    }
    g_origMenuScreenInit(self);
    if (EqualsNoCase(menuName, kMenuName_Dlss)) {
        SyncAllDlssMenuItems(true);
    }
}

void* __cdecl Hook_zCMenuItem_Create(const G2ZString& name) {
    const char* id = name.CStr();
    const bool isOurs = EqualsNoCase(id, kItemId_OptDlss) || StartsWithNoCase(id, "MENUITEM_DLSS_");
    if (!isOurs) {
        return g_origItemCreate(name);
    }

    // Reuse cached item from our exact registry (avoids ZenGin's binary search on unsorted itemList)
    if (void* existing = G2FindOurItem(id)) {
        ++FieldAt<int>(existing, kItemOff_RefCtr);
        return existing;
    }

    void* created = EqualsNoCase(id, kItemId_OptDlss)
        ? CreateOptDlssEntry(g_activeOptionsMenuForCreate)
        : CreateDlssSubmenuItem(id);
    if (created) {
        G2RegisterOurItem(id, created);
    }
    return created;
}

int __fastcall Hook_zCMenuItemChoice_ToggleValue(void* self, void* /*edx*/, int step, int loop) {
    const int res = g_origChoiceToggle(self, step, loop);
    OnDlssChoiceChanged(self);
    return res;
}

int __fastcall Hook_zCMenuItemSlider_ToggleValue(void* self, void* /*edx*/, int step, int loop) {
    const int res = g_origSliderToggle(self, step, loop);
    OnDlssSliderChanged(self);
    return res;
}

bool VerifyGothic26Binary() {
    // Verify Gothic 2.6 (fix) code is mapped at zCMenu::SetByScript (accepts stock prologue
    // 0x6A 0xFF 0x68 OR an existing Union/SystemPack JMP detour 0xE9 so we chain cleanly!)
    __try {
        const auto* p = reinterpret_cast<const uint8_t*>(kAddr_zCMenu_SetByScript);
        const bool stockPrologue = (p[0] == 0x6A && p[1] == 0xFF && p[2] == 0x68);
        const bool chainedDetour = (p[0] == 0xE9);
        return stockPrologue || chainedDetour;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

void G2DLSSMenu::InstallHooks() {
#ifdef BUILD_GOTHIC_2_6_fix
    static bool s_installed = false;
    if (s_installed || !VerifyGothic26Binary()) {
        return;
    }
    s_installed = true;

    DetourAttach(&reinterpret_cast<PVOID&>(g_origMenuSetByScript), Hook_zCMenu_SetByScript);
    DetourAttach(&reinterpret_cast<PVOID&>(g_origMenuHandleEvent), Hook_zCMenu_HandleEvent);
    DetourAttach(&reinterpret_cast<PVOID&>(g_origMenuScreenInit),  Hook_zCMenu_ScreenInit);
    DetourAttach(&reinterpret_cast<PVOID&>(g_origItemCreate),      Hook_zCMenuItem_Create);
    DetourAttach(&reinterpret_cast<PVOID&>(g_origChoiceToggle),    Hook_zCMenuItemChoice_ToggleValue);
    DetourAttach(&reinterpret_cast<PVOID&>(g_origSliderToggle),    Hook_zCMenuItemSlider_ToggleValue);
#endif
}
