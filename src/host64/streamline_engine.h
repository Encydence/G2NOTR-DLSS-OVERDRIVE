#pragma once

#include "host64/sl_abi_compat.h"
#include "shared/ipc_protocol.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdint>
#include <string>

namespace g2dlss::host64 {

struct StreamlineCapabilities {
    bool interposerLoaded = false;
    bool initialized      = false;
    bool dlssSupported    = false;
    bool dlssgSupported   = false;
    bool reflexSupported  = false;
    bool pclSupported     = false;
    uint32_t dlssgMaxGeneratedFrames = 1;
    uint32_t dlssgActiveMultiplier   = 1;
    bool dlssActive       = false;
    bool dlssgActive      = false;
};

// Manages NVIDIA Streamline SDK lifecycle inside the 64-bit host process:
//   - sl.dlss   (DLSS Super Resolution & DLAA)
//   - sl.dlss_g (DLSS Frame Generation & RTX 50 Multi-Frame Generation)
//   - sl.reflex (NVIDIA Reflex Low Latency + Boost)
//   - sl.pcl    (PC Latency markers & telemetry)
class StreamlineEngine {
public:
    ~StreamlineEngine();

    bool LoadAndInit(const std::wstring& hostDir, const std::wstring& streamlineSubdir);
    void Shutdown();

    // Queries Streamline-proxied DXGI factory & D3D12 device creation so DLSS-G
    // cleanly intercepts Present on our SwapChain with zero fragile hooks.
    HRESULT CreateProxiedDXGIFactory(REFIID riid, void** ppFactory);
    HRESULT CreateProxiedD3D12Device(IUnknown* adapter, D3D_FEATURE_LEVEL minLevel, REFIID riid, void** ppDevice);

    bool BindD3D12Device(ID3D12Device* device, IDXGIAdapter* adapter);
    bool UpgradeInterface(void** baseInterface);

    // Queries NVIDIA's recommended internal render size for a given DLSS mode
    bool QueryOptimalDlssResolution(
        ipc::DlssMode mode,
        uint32_t outputWidth,
        uint32_t outputHeight,
        uint32_t& outRenderWidth,
        uint32_t& outRenderHeight);

    // Called on BeginFrame IPC: acquires frame token, applies Reflex options, sleeps, marks SimStart
    bool BeginFrame(uint64_t frameIndex, const ipc::ModSettingsBlock& settings, bool gameFocused);
    void MarkSimulationEnd();
    void MarkRenderSubmitStart();
    void MarkRenderSubmitEnd();
    void MarkPresentStart();
    void MarkPresentEnd();

    // Sets common camera constants for DLSS SR and DLSS FG (may force reset during FG re-enable / flush)
    bool SetFrameConstants(const ipc::FrameCameraData& cam, bool dlssOrFgActive, bool forceReset = false);

    // Evaluates whether DLSS-G needs a flush/reset this frame (call before SetFrameConstants!)
    bool AdvanceFrameGenState(const ipc::ModSettingsBlock& settings, bool gameFocused);

    // Evaluates DLSS Super Resolution (inputColor -> upscaledColor) on cmdList
    bool EvaluateDlssSuperResolution(
        ID3D12GraphicsCommandList* cmdList,
        const ipc::ModSettingsBlock& settings,
        ID3D12Resource* inputColor,
        D3D12_RESOURCE_STATES inputColorState,
        ID3D12Resource* outputColor,
        D3D12_RESOURCE_STATES outputColorState,
        ID3D12Resource* depthTex,
        D3D12_RESOURCE_STATES depthState,
        ID3D12Resource* mvecTex,
        D3D12_RESOURCE_STATES mvecState,
        uint32_t renderWidth,
        uint32_t renderHeight,
        uint32_t outputWidth,
        uint32_t outputHeight);

    // Configures DLSS Frame Generation & tags HUD-less HDR + UI + Depth + MVec before SwapChain::Present
    void PrepareFrameGeneration(
        ID3D12GraphicsCommandList* cmdList,
        const ipc::ModSettingsBlock& settings,
        ID3D12Resource* depthTex,
        D3D12_RESOURCE_STATES depthState,
        ID3D12Resource* mvecTex,
        D3D12_RESOURCE_STATES mvecState,
        ID3D12Resource* hudlessHdrTex,
        D3D12_RESOURCE_STATES hudlessState,
        ID3D12Resource* uiOverlayTex,
        D3D12_RESOURCE_STATES uiState,
        uint32_t renderWidth,
        uint32_t renderHeight,
        uint32_t outputWidth,
        uint32_t outputHeight,
        DXGI_FORMAT backbufferFormat,
        uint32_t backbufferCount,
        bool gameFocused);

    void FreeDlssResources();
    void FreeAllResources();
    float QueryAveragePcLatencyMs();

    const StreamlineCapabilities& Caps() const { return caps_; }

private:
    bool ResolveExports();

    using PFun_slInit               = sl::Result (*)(const sl::Preferences&, uint64_t);
    using PFun_slShutdown           = sl::Result (*)();
    using PFun_slIsFeatureSupported = sl::Result (*)(sl::Feature, const sl::AdapterInfo&);
    using PFun_slSetD3DDevice       = sl::Result (*)(void*);
    using PFun_slUpgradeInterface   = sl::Result (*)(void**);
    using PFun_slGetNewFrameToken   = sl::Result (*)(sl::FrameToken*&, const uint32_t*);
    using PFun_slSetConstants       = sl::Result (*)(const sl::Constants&, const sl::FrameToken&, const sl::ViewportHandle&);
    using PFun_slSetTagForFrame     = sl::Result (*)(const sl::FrameToken&, const sl::ViewportHandle&, const sl::ResourceTag*, uint32_t, void*);
    using PFun_slEvaluateFeature    = sl::Result (*)(sl::Feature, const sl::FrameToken&, const sl::BaseStructure* const*, uint32_t, void*);
    using PFun_slFreeResources      = sl::Result (*)(sl::Feature, const sl::ViewportHandle&);
    using PFun_slGetFeatureFunction = sl::Result (*)(sl::Feature, const char*, void*&);

    using PFun_slDLSSSetOptions         = sl::Result (*)(const sl::ViewportHandle&, const sl::DLSSOptions&);
    using PFun_slDLSSGetOptimalSettings = sl::Result (*)(const sl::DLSSOptions&, sl::DLSSOptimalSettings&);
    using PFun_slDLSSGSetOptions        = sl::Result (*)(const sl::ViewportHandle&, const sl::DLSSGOptions&);
    using PFun_slDLSSGGetState          = sl::Result (*)(const sl::ViewportHandle&, sl::DLSSGState&, const sl::DLSSGOptions*);
    using PFun_slReflexSetOptions       = sl::Result (*)(const sl::ReflexOptions&);
    using PFun_slReflexSleep            = sl::Result (*)(const sl::FrameToken&);
    using PFun_slReflexGetState         = sl::Result (*)(sl::ReflexState&);
    using PFun_slPCLSetMarker           = sl::Result (*)(sl::PCLMarker, const sl::FrameToken&);

    using PFun_CreateDXGIFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
    using PFun_D3D12CreateDevice  = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);

    HMODULE interposer_ = nullptr;
    StreamlineCapabilities caps_{};
    sl::ViewportHandle viewport_{0};
    sl::FrameToken* frameToken_ = nullptr;

    PFun_slInit               fnInit_               = nullptr;
    PFun_slShutdown           fnShutdown_           = nullptr;
    PFun_slIsFeatureSupported fnIsFeatureSupported_ = nullptr;
    PFun_slSetD3DDevice       fnSetD3DDevice_       = nullptr;
    PFun_slUpgradeInterface   fnUpgradeInterface_   = nullptr;
    PFun_slGetNewFrameToken   fnGetNewFrameToken_   = nullptr;
    PFun_slSetConstants       fnSetConstants_       = nullptr;
    PFun_slSetTagForFrame     fnSetTagForFrame_     = nullptr;
    PFun_slEvaluateFeature    fnEvaluateFeature_    = nullptr;
    PFun_slFreeResources      fnFreeResources_      = nullptr;
    PFun_slGetFeatureFunction fnGetFeatureFunction_ = nullptr;

    PFun_slDLSSSetOptions         fnDLSSSetOptions_         = nullptr;
    PFun_slDLSSGetOptimalSettings fnDLSSGetOptimalSettings_ = nullptr;
    PFun_slDLSSGSetOptions        fnDLSSGSetOptions_        = nullptr;
    PFun_slDLSSGGetState          fnDLSSGGetState_          = nullptr;
    PFun_slReflexSetOptions       fnReflexSetOptions_       = nullptr;
    PFun_slReflexSleep            fnReflexSleep_            = nullptr;
    PFun_slReflexGetState         fnReflexGetState_         = nullptr;
    PFun_slPCLSetMarker           fnPCLSetMarker_           = nullptr;

    PFun_CreateDXGIFactory2 fnCreateDXGIFactory2_ = nullptr;
    PFun_D3D12CreateDevice  fnD3D12CreateDevice_  = nullptr;

    // Cached DLSS options to avoid redundant per-frame slDLSSSetOptions overhead
    bool     dlssOptionsValid_  = false;
    uint32_t lastDlssMode_      = 0;
    uint32_t lastDlssPreset_    = 0;
    uint32_t lastDlssOutW_      = 0;
    uint32_t lastDlssOutH_      = 0;
    uint32_t lastDlssAutoExp_   = 0;
    float    lastDlssSharpness_ = -1.0f;

    // Cached optimal DLSS resolution query to avoid redundant per-frame NGX calls
    bool     optCacheValid_     = false;
    uint32_t optCacheMode_      = 0;
    uint32_t optCacheOutW_      = 0;
    uint32_t optCacheOutH_      = 0;
    uint32_t optCacheRenderW_   = 0;
    uint32_t optCacheRenderH_   = 0;

    // DLSS-G toggle & MFG multiplier flush state machine (matches RDR2-DLSS-FG)
    bool     wasDlssgActive_             = false;
    bool     dlssgAllowThisFrame_        = false;
    bool     dlssgFlushThisFrame_        = false;
    uint32_t lastAppliedNumGenFrames_    = 0;
    uint32_t dlssgFlushFrames_           = 0;
    uint32_t dlssgPostEnableResetFrames_ = 0;
};

} // namespace g2dlss::host64
