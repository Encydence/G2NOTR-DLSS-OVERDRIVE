#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>
#include <cstdint>

// ============================================================================
// Drop-in Source-Level Integration Module for SaiyansKing/GD3D11
//
// Copy this file and G2DLSSIntegration.cpp into GD3D11/D3D11Engine/ and add
// the 6 hook calls in D3D11GraphicsEngineBase.cpp / D3D11GraphicsEngine.cpp
// (documented in gd3d11_integration/GD3D11_PATCH_GUIDE.md).
//
// Dynamically loads G2_DLSS_Bridge32.dll at runtime: if the DLL is absent,
// GD3D11 runs completely unmodified with zero overhead.
// ============================================================================

struct G2DLSS_FrameSubmitInfo;
struct G2DLSS_Telemetry;
struct G2DLSS_MenuSettings;

class G2DLSSIntegration {
public:
    static G2DLSSIntegration& Instance();

    // Call at end of D3D11GraphicsEngineBase::Init() after Device/Context/SwapChain creation
    bool OnInitialize(
        ID3D11Device* device,
        ID3D11DeviceContext* context,
        HWND gameHwnd,
        uint32_t outputWidth,
        uint32_t outputHeight);

    // Call in D3D11GraphicsEngineBase::~D3D11GraphicsEngineBase()
    void OnShutdown();

    // Call inside D3D11GraphicsEngineBase::OnResize()
    void OnResize(uint32_t outputWidth, uint32_t outputHeight);

    // Call at the very start of D3D11GraphicsEngine::OnStartUpdate() / DrawFrame()
    // Triggers NVIDIA Reflex Sleep + PCL SimulationStart and updates active render scale & jitter.
    void OnBeginFrame();

    // Returns current internal 3D scene resolution (scaled when DLSS SR is active; native when Off/DLAA)
    uint32_t GetRenderWidth() const { return renderWidth_; }
    uint32_t GetRenderHeight() const { return renderHeight_; }
    uint32_t GetOutputWidth() const { return outputWidth_; }
    uint32_t GetOutputHeight() const { return outputHeight_; }
    float GetJitterX() const { return jitterX_; }
    float GetJitterY() const { return jitterY_; }
    bool IsActive() const;

    // Applies Halton(2,3) subpixel jitter to GD3D11's 3D projection matrix (leave UI unjittered!)
    DirectX::XMFLOAT4X4 GetJitteredProjection(const DirectX::XMFLOAT4X4& unjitteredProj) const;

    // Scales display-space D3D11_VIEWPORTs (e.g. ZenGin 3840x2160) down to the active DLSS
    // internal render resolution (e.g. 2560x1440) when rendering to the scaled HDRBackBuffer,
    // while leaving shadowmaps, SwapChain backbuffer, and offscreen targets untouched.
    static void SetScaledViewports(ID3D11DeviceContext* ctx, UINT numViewports, const D3D11_VIEWPORT* viewports);
    template <typename T>
    static void SetScaledViewports(const Microsoft::WRL::ComPtr<T>& ctx, UINT numViewports, const D3D11_VIEWPORT* viewports) {
        SetScaledViewports(static_cast<ID3D11DeviceContext*>(ctx.Get()), numViewports, viewports);
    }

    // Call right BEFORE GD3D11 renders 2D UI / HUD / menus / dialogs.
    // Binds our dedicated native-res RGBA8 UI overlay render target (cleared to transparent black)
    // so 2D UI stays crisp at native resolution and completely separated from DLSS SR / DLSS FG.
    void BeginUIOverlayPass(ID3D11DeviceContext* context);
    void EndUIOverlayPass(ID3D11DeviceContext* context);

    // Call right BEFORE GD3D11's SDR tonemap/present in D3D11GraphicsEngine::Present().
    // Returns true if the 64-bit Streamline HDR host presented the frame (caller skips legacy Present).
    bool SubmitAndPresent(
        ID3D11Texture2D* hdrBackBufferLinear,
        ID3D11Texture2D* depthStencilTexture,
        ID3D11Texture2D* optionalObjectVelocity,
        const DirectX::XMFLOAT4X4& viewMatrix,
        const DirectX::XMFLOAT4X4& projMatrixUnjittered,
        const DirectX::XMFLOAT3& cameraPos,
        const DirectX::XMFLOAT3& cameraUp,
        const DirectX::XMFLOAT3& cameraRight,
        const DirectX::XMFLOAT3& cameraForward,
        float nearPlane,
        float farPlane,
        float fovVerticalRad,
        bool depthInverted = false,
        bool inputIsLinearHdr = true,
        bool resetHistory = false);

    // Query live FPS / FG / Latency / HDR telemetry
    bool QueryTelemetry(G2DLSS_Telemetry& outTelemetry) const;

    // Native Gothic 2 "Options -> DLSS Overdrive" menu settings bridge
    bool GetMenuSettings(G2DLSS_MenuSettings& outSettings) const;
    bool ApplyMenuSettings(const G2DLSS_MenuSettings& inSettings);

private:
    G2DLSSIntegration() = default;
    ~G2DLSSIntegration();

    bool EnsureUIOverlayTarget(ID3D11Device* device, uint32_t width, uint32_t height);
    bool LoadBridgeDll();
    void UnloadBridgeDll();

    using PFN_Init    = BOOL(__cdecl*)(ID3D11Device*, ID3D11DeviceContext*, HWND, uint32_t, uint32_t);
    using PFN_Shut    = void(__cdecl*)(void);
    using PFN_Resize  = BOOL(__cdecl*)(uint32_t, uint32_t);
    using PFN_Begin   = BOOL(__cdecl*)(uint64_t, uint32_t*, uint32_t*, float*, float*);
    using PFN_Jitter  = void(__cdecl*)(float*, uint32_t, uint32_t);
    using PFN_Submit  = BOOL(__cdecl*)(const G2DLSS_FrameSubmitInfo*);
    using PFN_Telem      = BOOL(__cdecl*)(G2DLSS_Telemetry*);
    using PFN_GetMenu    = BOOL(__cdecl*)(G2DLSS_MenuSettings*);
    using PFN_ApplyMenu  = BOOL(__cdecl*)(const G2DLSS_MenuSettings*);
    using PFN_Active     = BOOL(__cdecl*)(void);

    HMODULE bridgeDll_ = nullptr;
    PFN_Init      fnInit_      = nullptr;
    PFN_Shut      fnShut_      = nullptr;
    PFN_Resize    fnResize_    = nullptr;
    PFN_Begin     fnBegin_     = nullptr;
    PFN_Jitter    fnJitter_    = nullptr;
    PFN_Submit    fnSubmit_    = nullptr;
    PFN_Telem     fnTelem_     = nullptr;
    PFN_GetMenu   fnGetMenu_   = nullptr;
    PFN_ApplyMenu fnApplyMenu_ = nullptr;
    PFN_Active    fnActive_    = nullptr;

    ID3D11Device* device_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> uiOverlayTex_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> uiOverlayRtv_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> savedRtv_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> savedDsv_;
    bool uiPassActive_ = false;
    bool uiOverlayWrittenThisFrame_ = false;
    bool initAttempted_ = false;

    uint64_t frameIndex_ = 0;
    uint32_t outputWidth_ = 0;
    uint32_t outputHeight_ = 0;
    uint32_t renderWidth_ = 0;
    uint32_t renderHeight_ = 0;
    float jitterX_ = 0.0f;
    float jitterY_ = 0.0f;
};
