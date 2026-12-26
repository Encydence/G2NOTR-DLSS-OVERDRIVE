#pragma once

#include <cstdint>
#include <cstring>

// ============================================================================
// G2NOTR-DLSS-OVERDRIVE Cross-Bitness IPC Protocol (32-bit x86 <-> 64-bit x64)
//
// All structs are explicitly packed with fixed-width types and 8-byte
// alignment so memory layouts are 100% identical between Win32 (x86)
// Gothic2.exe + GD3D11 and Win64 (x64) G2_DLSS_Host64.exe.
// ============================================================================

namespace g2dlss::ipc {

constexpr uint32_t kProtocolMagic   = 0x4732444Cu; // "G2DL"
constexpr uint32_t kProtocolVersion = 1;
constexpr uint32_t kRingBufferCount = 3; // Triple-buffered zero-copy GPU ring

enum class DlssMode : uint32_t {
    Off              = 0,
    DLAA             = 1,
    Quality          = 2,
    Balanced         = 3,
    Performance      = 4,
    UltraPerformance = 5,
    Count
};

enum class DlssPreset : uint32_t {
    Default = 0,
    PresetA = 1,
    PresetB = 2,
    PresetC = 3,
    PresetD = 4,
    PresetE = 5,
    PresetJ = 10, // Transformer model (DLSS 4)
    PresetK = 11, // Transformer model (DLSS 4)
    PresetL = 12, // 2nd-gen Transformer model (DLSS 4.5 Ultra Performance)
    PresetM = 13, // 2nd-gen Transformer model (DLSS 4.5)
};

enum class FrameGenMode : uint32_t {
    Off     = 0,
    On      = 1,
    Auto    = 2,
    Dynamic = 3
};

enum class ReflexMode : uint32_t {
    Off               = 0,
    LowLatency        = 1,
    LowLatencyBoost   = 2
};

enum class HdrOutputMode : uint32_t {
    Off_SDR    = 0, // R8G8B8A8_UNORM + sRGB G2.2 Rec.709
    scRGB_FP16 = 1, // R16G16B16A16_FLOAT + Linear G1.0 Rec.709 (scRGB)
    HDR10_PQ   = 2  // R10G10B10A2_UNORM + ST.2084 PQ Rec.2020
};

enum class HdrToneMapper : uint32_t {
    AcesFilmicHDR  = 0, // Filmic HDR ACES (AP1 color space + peak-aware HDR shoulder)
    NeutralHDR     = 1, // Hue-preserving Neutral HDR (BT.2446 / Khronos peak roll-off)
    Count
};

enum class HostCommand : uint32_t {
    None            = 0,
    Configure       = 1, // Resize or recreate shared resources / swapchain
    BeginFrame      = 2, // Execute Reflex Sleep + PCL SimulationStart
    SubmitFrame     = 3, // Execute DLSS SR -> HDR Master -> DLSS FG -> Present
    Shutdown        = 4  // Clean host exit
};

enum class HostStatus : uint32_t {
    Uninitialized = 0,
    Ready         = 1,
    Running       = 2,
    DeviceLost    = 3,
    Error         = 4
};

struct alignas(8) Float4x4 {
    float m[16]{
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
};

struct alignas(8) Float3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float pad = 0.0f;
};

struct alignas(8) HdrConfigBlock {
    uint32_t outputMode         = static_cast<uint32_t>(HdrOutputMode::HDR10_PQ);
    uint32_t toneMapper         = static_cast<uint32_t>(HdrToneMapper::AcesFilmicHDR);
    float    peakLuminanceNits  = 1000.0f; // Peak luminance in nits [0..2000], default 1000
    float    minLuminanceNits   = 0.001f;  // Display black floor (OLED ~0.0005, LCD ~0.05)
    float    paperWhiteNits     = 200.0f;  // Diffuse SDR white / Game Brightness in HDR [0..2000], default 200
    float    uiBrightnessNits   = 200.0f;  // Gothic 2 HUD/menus/dialog text brightness (tracks Game Brightness)
    float    exposureBiasEV     = 0.0f;    // Scene exposure trim in EV stops (-3..+3)
    float    saturation         = 1.08f;   // Subtle HDR gamut vibrancy
    float    contrast           = 1.04f;   // Crisp HDR midtone contrast
    uint32_t inputIsLinearHDR   = 1;       // 1 = GD3D11 pre-tonemap FP16, 0 = extended sRGB->Linear
    uint32_t enableAutoHdrExpand = 1;      // Smoothly expand bright highlights (>1.0) if SDR input
    uint32_t pad0               = 0;
};

struct alignas(8) ModSettingsBlock {
    uint32_t dlssMode            = static_cast<uint32_t>(DlssMode::Quality);
    uint32_t dlssPreset          = static_cast<uint32_t>(DlssPreset::PresetM);
    float    dlssSharpness       = 0.0f;   // Optional RCAS / DLSS sharpness [0..1]
    uint32_t dlssAutoExposure    = 1;

    uint32_t frameGenMode        = static_cast<uint32_t>(FrameGenMode::On);
    uint32_t frameGenMultiplier  = 2;      // 2 = 2x FG (1 generated frame), 3/4/5/6 = MFG on RTX 50
    uint32_t reflexMode          = static_cast<uint32_t>(ReflexMode::LowLatencyBoost);
    uint32_t reflexFpsLimit      = 0;      // 0 = unlimited; >0 = Reflex internal frame limiter (FPS)

    uint32_t vsyncEnabled        = 0;      // Prefer G-Sync + driver V-Sync when using FG
    uint32_t allowTearing        = 1;
    uint32_t osdEnabled          = 0;      // OSD removed; all controls live inside Gothic 2 Options -> DLSS Overdrive
    uint32_t osdPinned           = 0;

    HdrConfigBlock hdr{};
};

struct alignas(8) FrameCameraData {
    Float4x4 viewMatrix{};
    Float4x4 projMatrixUnjittered{};
    Float4x4 viewProjUnjittered{};
    Float4x4 prevViewProjUnjittered{};
    Float4x4 clipToPrevClip{};
    Float4x4 prevClipToClip{};

    Float3   cameraPos{};
    Float3   cameraUp{0.0f, 1.0f, 0.0f, 0.0f};
    Float3   cameraRight{1.0f, 0.0f, 0.0f, 0.0f};
    Float3   cameraForward{0.0f, 0.0f, 1.0f, 0.0f};

    float    nearPlane       = 25.0f;    // ZenGin default ~25 cm (0.25m)
    float    farPlane        = 100000.0f;
    float    fovVerticalRad  = 1.134464f; // ~65 deg default Gothic 2 VFOV
    float    aspectRatio     = 16.0f / 9.0f;

    float    jitterOffsetX   = 0.0f;     // In render pixels [-0.5, 0.5]
    float    jitterOffsetY   = 0.0f;
    float    mvScaleX        = 1.0f;     // Scale to convert MV texture to UV [-1, 1]
    float    mvScaleY        = 1.0f;

    uint32_t depthInverted   = 0;        // Standard GD3D11 depth is 0=near, 1=far (0); reversed-Z = 1
    uint32_t mvJittered      = 0;
    uint32_t resetHistory    = 0;        // Set 1 on loading screen / teleport / cutscene cut
    uint32_t hasUiTexture    = 1;        // 1 if separate UI overlay texture is populated
};

struct alignas(8) SharedSurfaceDesc {
    uint32_t renderWidth   = 0;
    uint32_t renderHeight  = 0;
    uint32_t outputWidth   = 0;
    uint32_t outputHeight  = 0;

    uint32_t colorFormat   = 10; // DXGI_FORMAT_R16G16B16A16_FLOAT
    uint32_t depthFormat   = 41; // DXGI_FORMAT_R32_FLOAT
    uint32_t mvecFormat    = 34; // DXGI_FORMAT_R16G16_FLOAT
    uint32_t uiFormat      = 28; // DXGI_FORMAT_R8G8B8A8_UNORM

    uint64_t adapterLuidLow  = 0;
    int64_t  adapterLuidHigh = 0;
    uint64_t gameHwnd        = 0; // Stored as 64-bit integer for x86/x64 portability
    uint32_t ringSlots       = kRingBufferCount;
    uint32_t generationId    = 0; // Incremented every time shared textures are recreated
};

struct alignas(8) TelemetryBlock {
    uint32_t hostStatus              = static_cast<uint32_t>(HostStatus::Uninitialized);
    uint32_t streamlineInitialized   = 0;
    uint32_t dlssSupported           = 0;
    uint32_t dlssActive              = 0;
    uint32_t dlssgSupported          = 0;
    uint32_t dlssgActive             = 0;
    uint32_t dlssgMaxGeneratedFrames = 1;
    uint32_t dlssgActiveMultiplier   = 1;
    uint32_t reflexSupported         = 0;
    uint32_t pclSupported            = 0;
    uint32_t activeHdrMode           = 0; // Actual swapchain mode (may fallback to SDR)
    uint32_t monitorSupportsHdr      = 0;

    uint32_t optimalRenderWidth      = 0;
    uint32_t optimalRenderHeight     = 0;
    uint32_t activeOutputWidth       = 0;
    uint32_t activeOutputHeight      = 0;

    float    nativeFps               = 0.0f;
    float    presentedFps            = 0.0f;
    float    pcLatencyMs             = 0.0f;
    float    gpuFrameTimeMs          = 0.0f;
    float    displayMaxLuminanceNits = 1000.0f;
    float    reserved0               = 0.0f;
};

struct alignas(8) SharedMemoryBlock {
    uint32_t magic           = kProtocolMagic;
    uint32_t version         = kProtocolVersion;
    uint32_t clientPid       = 0;
    uint32_t hostPid         = 0;

    // Command channel (client writes payload, sets command + sequence, signals clientEvent)
    volatile uint32_t command         = static_cast<uint32_t>(HostCommand::None);
    volatile uint32_t commandSeq      = 0;
    volatile uint32_t ackSeq          = 0;
    volatile uint32_t activeRingSlot  = 0;

    // Synchronized frame metadata
    uint64_t frameIndex               = 0;
    uint64_t fenceValue               = 0;
    uint32_t gameFocused              = 1;
    uint32_t configRevision           = 1;
    uint32_t worldActive              = 0; // 1 = 3D gameplay active (hide & confine cursor)
    uint32_t padAlign0                = 0;

    // Short UTF-8 toast message shown in the OSD header after hotkey presses
    char     toastMessage[64]{};

    // Session prefix for named NT handles (e.g. "Local\\G2DLSS_12345")
    wchar_t  sessionPrefix[64]{};

    SharedSurfaceDesc surface{};
    ModSettingsBlock  settings{};
    FrameCameraData   camera{};
    TelemetryBlock    telemetry{};
};

// Naming helpers for cross-process NT handles (identical in 32-bit and 64-bit processes)
inline void FormatSharedMemName(wchar_t* dst, size_t count, uint32_t pid) {
    // Callers format using swprintf_s; kept header-only without <cstdio> dependency if needed.
    (void)dst; (void)count; (void)pid;
}

} // namespace g2dlss::ipc
