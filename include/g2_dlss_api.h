#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <cstdint>

#ifdef G2DLSS_BRIDGE_EXPORTS
#define G2DLSS_API __declspec(dllexport)
#else
#define G2DLSS_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Public C ABI for SaiyansKing GD3D11 <-> G2_DLSS_Bridge32.dll Integration
// ============================================================================

typedef struct G2DLSS_FrameSubmitInfo {
    uint64_t frameIndex;

    // 3D Scene linear HDR color (GD3D11 HDRBackBuffer BEFORE SDR tonemapping)
    // Preferred format: DXGI_FORMAT_R16G16B16A16_FLOAT (also accepts R11G11B10_FLOAT / R8G8B8A8_UNORM)
    ID3D11Texture2D* sceneHdrColor;

    // Hardware depth texture (R32_TYPELESS / D32_FLOAT / R24G8_TYPELESS / R32_FLOAT)
    ID3D11Texture2D* depthTexture;

    // Optional per-object dynamic velocity buffer (R16G16_FLOAT, UV delta current->prev).
    // When non-null, merged with camera depth reprojection inside CS_MotionVectors.hlsl.
    ID3D11Texture2D* optionalObjectVelocity;

    // Optional separate 2D UI / HUD overlay texture at native output resolution (R8G8B8A8_UNORM).
    // Enables HUD-less DLSS SR & DLSS FG plus dedicated HDR UI paper-white mastering.
    ID3D11Texture2D* uiOverlayTexture;

    // Row-major DirectXMath camera matrices (UNJITTERED projection!)
    float viewMatrix[16];
    float projMatrixUnjittered[16];

    float cameraPos[3];
    float cameraUp[3];
    float cameraRight[3];
    float cameraForward[3];

    float nearPlane;
    float farPlane;
    float fovVerticalRad;

    uint32_t depthInverted;    // 0 = standard Z (0 near, 1 far), 1 = reversed-Z (1 near, 0 far)
    uint32_t inputIsLinearHdr; // 1 = linear HDR pre-tonemap, 0 = sRGB tonemapped
    uint32_t resetHistory;     // 1 = loading screen / teleport / camera cut
} G2DLSS_FrameSubmitInfo;

typedef struct G2DLSS_Telemetry {
    uint32_t hostConnected;
    uint32_t dlssSupported;
    uint32_t dlssActive;
    uint32_t dlssgSupported;
    uint32_t dlssgActive;
    uint32_t dlssgMultiplier;
    uint32_t reflexSupported;
    uint32_t activeHdrMode;      // 0 = SDR, 1 = scRGB FP16, 2 = HDR10 PQ
    uint32_t renderWidth;
    uint32_t renderHeight;
    uint32_t outputWidth;
    uint32_t outputHeight;
    float    nativeFps;
    float    presentedFps;
    float    pcLatencyMs;
    float    peakLuminanceNits;
    float    paperWhiteNits;
    float    uiBrightnessNits;
} G2DLSS_Telemetry;

// Live settings structure shared between Gothic 2's native "Options -> DLSS Overdrive" menu
// and G2_DLSS_Bridge32.dll (automatically synced to G2_DLSS_Host64.exe & persisted to INI).
typedef struct G2DLSS_MenuSettings {
    uint32_t dlssEnabled;        // 0 = Off, 1 = On
    uint32_t dlssPresetMode;     // 1=DLAA, 2=Quality, 3=Balanced, 4=Performance, 5=Ultra Performance
    uint32_t dlssModel;          // 0=K (RTX 20/30), 1=M (RTX 40/50, default), 2=L (RTX 40/50)
    uint32_t fgEnabled;          // 0 = Off, 1 = On
    uint32_t fgMultiplier;       // 2..6 (clamped to maxFgMultiplier)
    uint32_t reflexMode;         // 0=Off (only when fgEnabled==0), 1=On, 2=On+Boost
    uint32_t hdrEnabled;         // 0 = Off (SDR), 1 = On
    float    peakBrightnessNits; // 0..2000 nits (default 1000)
    float    gameBrightnessNits; // 0..2000 nits (default 200; drives PaperWhite & UI brightness)
    uint32_t hdrColorSpace;      // 0 = HDR10 (PQ), 1 = scRGB
    uint32_t hdrToneMapper;      // 0 = ACES HDR, 1 = Neutral HDR

    // Read-only hardware capabilities populated by G2DLSS_GetMenuSettings
    uint32_t maxFgMultiplier;    // 2 on RTX 40, up to 6 on RTX 50
    uint32_t dlssSupported;
    uint32_t fgSupported;
    uint32_t hdrSupported;
    float    edidPeakNits;
} G2DLSS_MenuSettings;

G2DLSS_API BOOL __cdecl G2DLSS_Initialize(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    HWND gameHwnd,
    uint32_t outputWidth,
    uint32_t outputHeight);

G2DLSS_API void __cdecl G2DLSS_Shutdown(void);

G2DLSS_API BOOL __cdecl G2DLSS_Resize(uint32_t outputWidth, uint32_t outputHeight);

// Called at the very beginning of D3D11GraphicsEngine::OnStartUpdate / DrawFrame.
// Runs Reflex Sleep + PCL SimulationStart in the 64-bit host and outputs the active
// internal render resolution and Halton(2,3) pixel jitter offsets.
G2DLSS_API BOOL __cdecl G2DLSS_BeginFrame(
    uint64_t frameIndex,
    uint32_t* outRenderWidth,
    uint32_t* outRenderHeight,
    float* outJitterX,
    float* outJitterY);

// Convenience helper: jitters a row-major DirectX projection matrix in-place.
G2DLSS_API void __cdecl G2DLSS_ApplyProjectionJitter(
    float* projMatrixRowMajor16,
    uint32_t renderWidth,
    uint32_t renderHeight);

// Submits the frame to G2_DLSS_Host64.exe (DLSS SR -> HDR Master -> DLSS FG -> Present).
// Returns TRUE if the 64-bit host presented the frame (GD3D11 should skip its own Present).
// Returns FALSE if the host is inactive (GD3D11 should fall back to normal Present).
G2DLSS_API BOOL __cdecl G2DLSS_SubmitFrame(const G2DLSS_FrameSubmitInfo* info);

G2DLSS_API BOOL __cdecl G2DLSS_GetTelemetry(G2DLSS_Telemetry* outTelemetry);

G2DLSS_API BOOL __cdecl G2DLSS_GetMenuSettings(G2DLSS_MenuSettings* outSettings);

G2DLSS_API BOOL __cdecl G2DLSS_ApplyMenuSettings(const G2DLSS_MenuSettings* inSettings);

G2DLSS_API BOOL __cdecl G2DLSS_IsActive(void);

#ifdef __cplusplus
}
#endif
