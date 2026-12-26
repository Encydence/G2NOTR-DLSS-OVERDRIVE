#include "host64/streamline_engine.h"
#include "shared/camera_math.h"
#include "shared/logger.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <vector>

namespace g2dlss::host64 {

namespace {

void StreamlineLogCallback(sl::LogType type, const char* msg) {
    if (!msg) return;
    if (type == sl::LogType::eError) {
        G2_LOG_ERROR("[Streamline] %s", msg);
    } else if (type == sl::LogType::eWarn) {
        G2_LOG_WARN("[Streamline] %s", msg);
    } else {
        G2_LOG_DEBUG("[Streamline] %s", msg);
    }
}

sl::DLSSMode ToSlDlssMode(ipc::DlssMode m) {
    switch (m) {
        case ipc::DlssMode::Off:              return sl::DLSSMode::eOff;
        case ipc::DlssMode::DLAA:             return sl::DLSSMode::eDLAA;
        case ipc::DlssMode::Quality:          return sl::DLSSMode::eMaxQuality;
        case ipc::DlssMode::Balanced:         return sl::DLSSMode::eBalanced;
        case ipc::DlssMode::Performance:      return sl::DLSSMode::eMaxPerformance;
        case ipc::DlssMode::UltraPerformance: return sl::DLSSMode::eUltraPerformance;
        default:                              return sl::DLSSMode::eMaxQuality;
    }
}

sl::DLSSPreset ToSlDlssPreset(ipc::DlssPreset p) {
    return static_cast<sl::DLSSPreset>(static_cast<uint32_t>(p));
}

sl::Resource MakeD3D12TexResource(
    ID3D12Resource* res,
    D3D12_RESOURCE_STATES state,
    uint32_t width,
    uint32_t height,
    DXGI_FORMAT fmt) {
    sl::Resource r{};
    r.type = sl::ResourceType::eTex2d;
    r.native = res;
    r.state = static_cast<uint32_t>(state);
    r.width = width;
    r.height = height;
    r.nativeFormat = static_cast<uint32_t>(fmt);
    r.mipLevels = 1;
    r.arrayLayers = 1;
    return r;
}

sl::float4x4 ToSlMatrix(const ipc::Float4x4& src) {
    sl::float4x4 dst{};
    for (int r = 0; r < 4; ++r) {
        dst.row[r].x = src.m[r * 4 + 0];
        dst.row[r].y = src.m[r * 4 + 1];
        dst.row[r].z = src.m[r * 4 + 2];
        dst.row[r].w = src.m[r * 4 + 3];
    }
    return dst;
}

} // namespace

StreamlineEngine::~StreamlineEngine() {
    Shutdown();
}

bool StreamlineEngine::ResolveExports() {
    fnInit_               = reinterpret_cast<PFun_slInit>(GetProcAddress(interposer_, "slInit"));
    fnShutdown_           = reinterpret_cast<PFun_slShutdown>(GetProcAddress(interposer_, "slShutdown"));
    fnIsFeatureSupported_ = reinterpret_cast<PFun_slIsFeatureSupported>(GetProcAddress(interposer_, "slIsFeatureSupported"));
    fnSetD3DDevice_       = reinterpret_cast<PFun_slSetD3DDevice>(GetProcAddress(interposer_, "slSetD3DDevice"));
    fnUpgradeInterface_   = reinterpret_cast<PFun_slUpgradeInterface>(GetProcAddress(interposer_, "slUpgradeInterface"));
    fnGetNewFrameToken_   = reinterpret_cast<PFun_slGetNewFrameToken>(GetProcAddress(interposer_, "slGetNewFrameToken"));
    fnSetConstants_       = reinterpret_cast<PFun_slSetConstants>(GetProcAddress(interposer_, "slSetConstants"));
    fnSetTagForFrame_     = reinterpret_cast<PFun_slSetTagForFrame>(GetProcAddress(interposer_, "slSetTagForFrame"));
    fnEvaluateFeature_    = reinterpret_cast<PFun_slEvaluateFeature>(GetProcAddress(interposer_, "slEvaluateFeature"));
    fnFreeResources_      = reinterpret_cast<PFun_slFreeResources>(GetProcAddress(interposer_, "slFreeResources"));
    fnGetFeatureFunction_ = reinterpret_cast<PFun_slGetFeatureFunction>(GetProcAddress(interposer_, "slGetFeatureFunction"));

    fnCreateDXGIFactory2_ = reinterpret_cast<PFun_CreateDXGIFactory2>(GetProcAddress(interposer_, "CreateDXGIFactory2"));
    fnD3D12CreateDevice_  = reinterpret_cast<PFun_D3D12CreateDevice>(GetProcAddress(interposer_, "D3D12CreateDevice"));

    return fnInit_ && fnShutdown_ && fnIsFeatureSupported_ && fnSetD3DDevice_ &&
           fnGetNewFrameToken_ && fnSetConstants_ && fnSetTagForFrame_ &&
           fnEvaluateFeature_ && fnGetFeatureFunction_;
}

bool StreamlineEngine::LoadAndInit(const std::wstring& hostDir, const std::wstring& streamlineSubdir) {
    // Probe both relative to G2_DLSS_Host64.exe (e.g. Steam Workshop mod dir)
    // and current working directory (Gothic II\System\) for Streamline DLLs.
    wchar_t cwdBuf[MAX_PATH]{};
    GetCurrentDirectoryW(MAX_PATH, cwdBuf);
    const std::wstring cwdDir(cwdBuf);

    std::vector<std::wstring> candidateDirs = {
        hostDir + L"\\" + streamlineSubdir,
        cwdDir + L"\\" + streamlineSubdir,
        hostDir + L"\\GD3D11\\" + streamlineSubdir,
        cwdDir + L"\\GD3D11\\" + streamlineSubdir,
        hostDir,
        cwdDir
    };

    std::wstring slDir;
    std::wstring interposerPath;
    for (const auto& dir : candidateDirs) {
        const std::wstring probe = dir + L"\\sl.interposer.dll";
        if (GetFileAttributesW(probe.c_str()) != INVALID_FILE_ATTRIBUTES) {
            slDir = dir;
            interposerPath = probe;
            break;
        }
    }

    if (interposerPath.empty()) {
        G2_LOG_WARN("sl.interposer.dll not found in '%ls\\%ls' or '%ls\\%ls'. Running in Native HDR-only fallback mode.",
            hostDir.c_str(), streamlineSubdir.c_str(), cwdDir.c_str(), streamlineSubdir.c_str());
        return false;
    }

    interposer_ = LoadLibraryExW(
        interposerPath.c_str(),
        nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);

    if (!interposer_) {
        G2_LOG_WARN("Failed to load sl.interposer.dll at %ls (err=%lu). Running in Native HDR-only fallback mode.",
            interposerPath.c_str(), GetLastError());
        return false;
    }

    caps_.interposerLoaded = true;
    if (!ResolveExports()) {
        G2_LOG_ERROR("Failed to resolve required Streamline core exports from sl.interposer.dll");
        FreeLibrary(interposer_);
        interposer_ = nullptr;
        return false;
    }

    const wchar_t* pluginPaths[1] = { slDir.c_str() };
    const sl::Feature features[4] = {
        sl::kFeatureDLSS,
        sl::kFeatureDLSS_G,
        sl::kFeatureReflex,
        sl::kFeaturePCL
    };

    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = sl::LogLevel::eDefault;
    pref.pathsToPlugins = pluginPaths;
    pref.numPathsToPlugins = 1;
    pref.pathToLogsAndData = hostDir.c_str();
    pref.logMessageCallback = &StreamlineLogCallback;
    pref.flags = static_cast<sl::PreferenceFlags>(
        static_cast<uint64_t>(sl::PreferenceFlags::eUseFrameBasedResourceTagging) |
        static_cast<uint64_t>(sl::PreferenceFlags::eAllowOTA));
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = 4;
    pref.applicationId = 231313132u; // Streamline custom app ID
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "ZenGin-GD3D11";
    pref.renderAPI = sl::RenderAPI::eD3D12;

    const sl::Result res = fnInit_(pref, sl::kSDKVersion);
    if (res != sl::Result::eOk) {
        G2_LOG_ERROR("slInit failed with Result=%d", static_cast<int>(res));
        return false;
    }

    caps_.initialized = true;
    G2_LOG_INFO("NVIDIA Streamline initialized successfully from %ls", slDir.c_str());
    return true;
}

void StreamlineEngine::Shutdown() {
    dlssOptionsValid_ = false;
    optCacheValid_ = false;
    wasDlssgActive_ = false;
    lastAppliedNumGenFrames_ = 0;
    dlssgFlushFrames_ = 0;
    dlssgPostEnableResetFrames_ = 0;
    if (caps_.initialized && fnShutdown_) {
        fnShutdown_();
    }
    caps_ = {};
    frameToken_ = nullptr;
    if (interposer_) {
        FreeLibrary(interposer_);
        interposer_ = nullptr;
    }
}

HRESULT StreamlineEngine::CreateProxiedDXGIFactory(REFIID riid, void** ppFactory) {
    if (caps_.initialized && fnCreateDXGIFactory2_) {
        return fnCreateDXGIFactory2_(0, riid, ppFactory);
    }
    return CreateDXGIFactory2(0, riid, ppFactory);
}

HRESULT StreamlineEngine::CreateProxiedD3D12Device(
    IUnknown* adapter,
    D3D_FEATURE_LEVEL minLevel,
    REFIID riid,
    void** ppDevice) {
    if (caps_.initialized && fnD3D12CreateDevice_) {
        return fnD3D12CreateDevice_(adapter, minLevel, riid, ppDevice);
    }
    return D3D12CreateDevice(adapter, minLevel, riid, ppDevice);
}

bool StreamlineEngine::UpgradeInterface(void** baseInterface) {
    if (!caps_.initialized || !fnUpgradeInterface_ || !baseInterface) {
        return false;
    }
    return fnUpgradeInterface_(baseInterface) == sl::Result::eOk;
}

bool StreamlineEngine::BindD3D12Device(ID3D12Device* device, IDXGIAdapter* adapter) {
    if (!caps_.initialized || !device) {
        return false;
    }

    if (fnSetD3DDevice_(device) != sl::Result::eOk) {
        G2_LOG_ERROR("slSetD3DDevice failed");
        return false;
    }

    DXGI_ADAPTER_DESC desc{};
    sl::AdapterInfo adapterInfo{};
    if (adapter && SUCCEEDED(adapter->GetDesc(&desc))) {
        adapterInfo.deviceLUID = reinterpret_cast<uint8_t*>(&desc.AdapterLuid);
        adapterInfo.deviceLUIDSizeInBytes = sizeof(LUID);
    }

    caps_.dlssSupported   = (fnIsFeatureSupported_(sl::kFeatureDLSS, adapterInfo)   == sl::Result::eOk);
    caps_.dlssgSupported  = (fnIsFeatureSupported_(sl::kFeatureDLSS_G, adapterInfo) == sl::Result::eOk);
    caps_.reflexSupported = (fnIsFeatureSupported_(sl::kFeatureReflex, adapterInfo) == sl::Result::eOk);
    caps_.pclSupported    = (fnIsFeatureSupported_(sl::kFeaturePCL, adapterInfo)    == sl::Result::eOk);

    auto loadFn = [&](sl::Feature feat, const char* name, auto& outPtr) {
        void* raw = nullptr;
        if (fnGetFeatureFunction_(feat, name, raw) == sl::Result::eOk) {
            outPtr = reinterpret_cast<std::remove_reference_t<decltype(outPtr)>>(raw);
        }
    };

    if (caps_.dlssSupported) {
        loadFn(sl::kFeatureDLSS, "slDLSSSetOptions", fnDLSSSetOptions_);
        loadFn(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", fnDLSSGetOptimalSettings_);
    }
    if (caps_.dlssgSupported) {
        loadFn(sl::kFeatureDLSS_G, "slDLSSGSetOptions", fnDLSSGSetOptions_);
        loadFn(sl::kFeatureDLSS_G, "slDLSSGGetState", fnDLSSGGetState_);
    }
    if (caps_.reflexSupported) {
        loadFn(sl::kFeatureReflex, "slReflexSetOptions", fnReflexSetOptions_);
        loadFn(sl::kFeatureReflex, "slReflexSleep", fnReflexSleep_);
        loadFn(sl::kFeatureReflex, "slReflexGetState", fnReflexGetState_);
    }
    if (caps_.pclSupported) {
        loadFn(sl::kFeaturePCL, "slPCLSetMarker", fnPCLSetMarker_);
    }

    // Probe max MFG multiplier on RTX 40/50
    if (caps_.dlssgSupported && fnDLSSGGetState_) {
        sl::DLSSGState st{};
        if (fnDLSSGGetState_(viewport_, st, nullptr) == sl::Result::eOk) {
            caps_.dlssgMaxGeneratedFrames = std::max(1u, st.numFramesToGenerateMax);
        }
    }

    G2_LOG_INFO("Streamline bound: DLSS=%d, DLSS-G=%d (maxGen=%u), Reflex=%d, PCL=%d",
        caps_.dlssSupported ? 1 : 0,
        caps_.dlssgSupported ? 1 : 0,
        caps_.dlssgMaxGeneratedFrames,
        caps_.reflexSupported ? 1 : 0,
        caps_.pclSupported ? 1 : 0);
    return true;
}

bool StreamlineEngine::QueryOptimalDlssResolution(
    ipc::DlssMode mode,
    uint32_t outputWidth,
    uint32_t outputHeight,
    uint32_t& outRenderWidth,
    uint32_t& outRenderHeight) {
    if (mode == ipc::DlssMode::Off || mode == ipc::DlssMode::DLAA) {
        outRenderWidth = outputWidth;
        outRenderHeight = outputHeight;
        return true;
    }

    const uint32_t modeU32 = static_cast<uint32_t>(mode);
    if (optCacheValid_ && optCacheMode_ == modeU32 &&
        optCacheOutW_ == outputWidth && optCacheOutH_ == outputHeight) {
        outRenderWidth = optCacheRenderW_;
        outRenderHeight = optCacheRenderH_;
        return true;
    }

    if (caps_.dlssSupported && fnDLSSGetOptimalSettings_) {
        sl::DLSSOptions opt{};
        opt.mode = ToSlDlssMode(mode);
        opt.outputWidth = outputWidth;
        opt.outputHeight = outputHeight;

        sl::DLSSOptimalSettings optimal{};
        if (fnDLSSGetOptimalSettings_(opt, optimal) == sl::Result::eOk &&
            optimal.optimalRenderWidth >= 64 && optimal.optimalRenderHeight >= 64) {
            outRenderWidth = optimal.optimalRenderWidth;
            outRenderHeight = optimal.optimalRenderHeight;
            optCacheValid_ = true;
            optCacheMode_ = modeU32;
            optCacheOutW_ = outputWidth;
            optCacheOutH_ = outputHeight;
            optCacheRenderW_ = outRenderWidth;
            optCacheRenderH_ = outRenderHeight;
            return true;
        }
    }

    math::ComputeDefaultDlssRenderSize(mode, outputWidth, outputHeight, outRenderWidth, outRenderHeight);
    optCacheValid_ = true;
    optCacheMode_ = modeU32;
    optCacheOutW_ = outputWidth;
    optCacheOutH_ = outputHeight;
    optCacheRenderW_ = outRenderWidth;
    optCacheRenderH_ = outRenderHeight;
    return true;
}

bool StreamlineEngine::BeginFrame(uint64_t frameIndex, const ipc::ModSettingsBlock& settings, bool gameFocused) {
    if (!caps_.initialized || !fnGetNewFrameToken_) {
        return false;
    }

    const uint32_t idx32 = static_cast<uint32_t>(frameIndex & 0xFFFFFFFFu);
    if (fnGetNewFrameToken_(frameToken_, &idx32) != sl::Result::eOk || !frameToken_) {
        return false;
    }

    // DLSS Frame Generation requires Reflex to be active
    const bool fgRequested = (static_cast<ipc::FrameGenMode>(settings.frameGenMode) != ipc::FrameGenMode::Off) &&
                             caps_.dlssgSupported && gameFocused;

    if (caps_.reflexSupported && fnReflexSetOptions_) {
        sl::ReflexOptions ropt{};
        const auto cfgMode = static_cast<ipc::ReflexMode>(settings.reflexMode);
        if (cfgMode == ipc::ReflexMode::Off && fgRequested) {
            ropt.mode = sl::ReflexMode::eLowLatency;
        } else if (cfgMode == ipc::ReflexMode::LowLatency) {
            ropt.mode = sl::ReflexMode::eLowLatency;
        } else if (cfgMode == ipc::ReflexMode::LowLatencyBoost) {
            ropt.mode = sl::ReflexMode::eLowLatencyWithBoost;
        } else {
            ropt.mode = sl::ReflexMode::eOff;
        }
        ropt.frameLimitUs = (settings.reflexFpsLimit > 0) ? (1000000u / settings.reflexFpsLimit) : 0u;
        ropt.useMarkersToOptimize = false;
        fnReflexSetOptions_(ropt);

        if (ropt.mode != sl::ReflexMode::eOff && fnReflexSleep_) {
            fnReflexSleep_(*frameToken_);
        }
    }

    if (caps_.pclSupported && fnPCLSetMarker_) {
        fnPCLSetMarker_(sl::PCLMarker::eSimulationStart, *frameToken_);
    }

    return true;
}

void StreamlineEngine::MarkSimulationEnd() {
    if (caps_.pclSupported && fnPCLSetMarker_ && frameToken_) {
        fnPCLSetMarker_(sl::PCLMarker::eSimulationEnd, *frameToken_);
    }
}

void StreamlineEngine::MarkRenderSubmitStart() {
    if (caps_.pclSupported && fnPCLSetMarker_ && frameToken_) {
        fnPCLSetMarker_(sl::PCLMarker::eRenderSubmitStart, *frameToken_);
    }
}

void StreamlineEngine::MarkRenderSubmitEnd() {
    if (caps_.pclSupported && fnPCLSetMarker_ && frameToken_) {
        fnPCLSetMarker_(sl::PCLMarker::eRenderSubmitEnd, *frameToken_);
    }
}

void StreamlineEngine::MarkPresentStart() {
    if (caps_.pclSupported && fnPCLSetMarker_ && frameToken_) {
        fnPCLSetMarker_(sl::PCLMarker::ePresentStart, *frameToken_);
    }
}

void StreamlineEngine::MarkPresentEnd() {
    if (caps_.pclSupported && fnPCLSetMarker_ && frameToken_) {
        fnPCLSetMarker_(sl::PCLMarker::ePresentEnd, *frameToken_);
    }
}

bool StreamlineEngine::AdvanceFrameGenState(const ipc::ModSettingsBlock& settings, bool gameFocused) {
    const auto fgMode = static_cast<ipc::FrameGenMode>(settings.frameGenMode);
    const bool wantDlssg = caps_.dlssgSupported && (fgMode != ipc::FrameGenMode::Off) && gameFocused;
    const uint32_t targetGen = std::clamp(
        settings.frameGenMultiplier > 1 ? (settings.frameGenMultiplier - 1u) : 1u,
        1u,
        std::max(1u, caps_.dlssgMaxGeneratedFrames));

    if (wantDlssg && lastAppliedNumGenFrames_ != 0 && targetGen != lastAppliedNumGenFrames_) {
        G2_LOG_INFO("DLSS-G multiplier changed (%ux -> %ux); flushing temporal history cleanly.",
            lastAppliedNumGenFrames_ + 1u, targetGen + 1u);
        lastAppliedNumGenFrames_ = targetGen;
        dlssgFlushFrames_ = 3;
        dlssgPostEnableResetFrames_ = 2;
    }

    dlssgFlushThisFrame_ = (dlssgFlushFrames_ > 0);
    if (dlssgFlushThisFrame_) {
        --dlssgFlushFrames_;
    }

    dlssgAllowThisFrame_ = wantDlssg && !dlssgFlushThisFrame_;
    if (dlssgAllowThisFrame_ && !wasDlssgActive_) {
        dlssgPostEnableResetFrames_ = std::max(dlssgPostEnableResetFrames_, 2u);
    }

    bool forceReset = dlssgFlushThisFrame_ || (dlssgPostEnableResetFrames_ > 0);
    if (dlssgAllowThisFrame_ && dlssgPostEnableResetFrames_ > 0) {
        --dlssgPostEnableResetFrames_;
    }
    return forceReset;
}

bool StreamlineEngine::SetFrameConstants(const ipc::FrameCameraData& cam, bool dlssOrFgActive, bool forceReset) {
    if (!caps_.initialized || !fnSetConstants_ || !frameToken_ || !dlssOrFgActive) {
        return false;
    }

    sl::Constants c{};
    c.cameraViewToClip = ToSlMatrix(cam.projMatrixUnjittered);
    ipc::Float4x4 invProj{};
    if (math::InvertMatrix4x4(cam.projMatrixUnjittered, invProj)) {
        c.clipToCameraView = ToSlMatrix(invProj);
    }
    c.clipToPrevClip = ToSlMatrix(cam.clipToPrevClip);
    c.prevClipToClip = ToSlMatrix(cam.prevClipToClip);

    c.jitterOffset = { cam.jitterOffsetX, cam.jitterOffsetY };
    c.mvecScale = { cam.mvScaleX, cam.mvScaleY };
    c.cameraPinholeOffset = { 0.0f, 0.0f };
    c.cameraPos = { cam.cameraPos.x, cam.cameraPos.y, cam.cameraPos.z };
    c.cameraUp = { cam.cameraUp.x, cam.cameraUp.y, cam.cameraUp.z };
    c.cameraRight = { cam.cameraRight.x, cam.cameraRight.y, cam.cameraRight.z };
    c.cameraFwd = { cam.cameraForward.x, cam.cameraForward.y, cam.cameraForward.z };

    c.cameraNear = cam.nearPlane;
    c.cameraFar = cam.farPlane;
    c.cameraFOV = cam.fovVerticalRad;
    c.cameraAspectRatio = cam.aspectRatio;
    c.depthInverted = cam.depthInverted ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.cameraMotionIncluded = sl::Boolean::eTrue;
    c.motionVectors3D = sl::Boolean::eFalse;
    c.reset = (cam.resetHistory || forceReset) ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.orthographicProjection = sl::Boolean::eFalse;
    c.motionVectorsDilated = sl::Boolean::eFalse;
    c.motionVectorsJittered = cam.mvJittered ? sl::Boolean::eTrue : sl::Boolean::eFalse;

    return fnSetConstants_(c, *frameToken_, viewport_) == sl::Result::eOk;
}

bool StreamlineEngine::EvaluateDlssSuperResolution(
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
    uint32_t outputHeight) {
    caps_.dlssActive = false;

    const auto mode = static_cast<ipc::DlssMode>(settings.dlssMode);
    if (!caps_.dlssSupported || mode == ipc::DlssMode::Off || !frameToken_ || !fnDLSSSetOptions_ || !fnEvaluateFeature_) {
        return false;
    }

    // Selectable DLSS Transformer model: K (11, RTX 20/30), M (13, RTX 40/50), L (12, RTX 40/50)
    ipc::DlssPreset selectedPreset = ipc::DlssPreset::PresetM;
    if (settings.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetK)) {
        selectedPreset = ipc::DlssPreset::PresetK;
    } else if (settings.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetL)) {
        selectedPreset = ipc::DlssPreset::PresetL;
    }
    const sl::DLSSPreset preset = ToSlDlssPreset(selectedPreset);
    const uint32_t effectivePresetU32 = static_cast<uint32_t>(preset);

    // Match sl::DLSSMode strictly to the actual incoming renderWidth/outputWidth ratio so
    // native frames use eDLAA and single transition frames before GD3D11 OnResize finishes
    // never trigger NGX 0xbad00005 (InvalidParameter).
    sl::DLSSMode effectiveSlMode = ToSlDlssMode(mode);
    if (renderWidth == outputWidth && renderHeight == outputHeight) {
        effectiveSlMode = sl::DLSSMode::eDLAA;
    } else if (outputWidth > 0) {
        uint32_t expectedW = outputWidth;
        uint32_t expectedH = outputHeight;
        QueryOptimalDlssResolution(mode, outputWidth, outputHeight, expectedW, expectedH);
        const int diffW = std::abs(static_cast<int>(renderWidth) - static_cast<int>(expectedW));
        const int diffH = std::abs(static_cast<int>(renderHeight) - static_cast<int>(expectedH));
        if (diffW > 16 || diffH > 16) {
            const float ratio = static_cast<float>(renderWidth) / static_cast<float>(outputWidth);
            if (ratio <= 0.38f)      effectiveSlMode = sl::DLSSMode::eUltraPerformance;
            else if (ratio <= 0.54f) effectiveSlMode = sl::DLSSMode::eMaxPerformance;
            else if (ratio <= 0.62f) effectiveSlMode = sl::DLSSMode::eBalanced;
            else                     effectiveSlMode = sl::DLSSMode::eMaxQuality;
        }
    }

    const uint32_t modeKey = static_cast<uint32_t>(effectiveSlMode);
    const bool optionsChanged =
        !dlssOptionsValid_ ||
        lastDlssMode_ != modeKey ||
        lastDlssPreset_ != effectivePresetU32 ||
        lastDlssOutW_ != outputWidth ||
        lastDlssOutH_ != outputHeight ||
        lastDlssAutoExp_ != settings.dlssAutoExposure ||
        lastDlssSharpness_ != settings.dlssSharpness;

    if (optionsChanged) {
        sl::DLSSOptions opt{};
        opt.mode = effectiveSlMode;
        opt.outputWidth = outputWidth;
        opt.outputHeight = outputHeight;
        opt.sharpness = settings.dlssSharpness;
        opt.colorBuffersHDR = sl::Boolean::eTrue; // Scene input is always linear FP16 HDR!
        opt.useAutoExposure = settings.dlssAutoExposure ? sl::Boolean::eTrue : sl::Boolean::eFalse;
        opt.dlaaPreset             = preset;
        opt.qualityPreset          = preset;
        opt.balancedPreset         = preset;
        opt.performancePreset      = preset;
        opt.ultraPerformancePreset = preset;
        opt.ultraQualityPreset     = preset;

        const sl::Result optRes = fnDLSSSetOptions_(viewport_, opt);
        if (optRes != sl::Result::eOk) {
            static bool s_loggedOptErr = false;
            if (!s_loggedOptErr) {
                s_loggedOptErr = true;
                G2_LOG_WARN("slDLSSSetOptions failed: res=%d (mode=%u, %ux%u -> %ux%u)",
                    static_cast<int>(optRes), static_cast<unsigned>(effectiveSlMode),
                    renderWidth, renderHeight, outputWidth, outputHeight);
            }
            return false;
        }

        dlssOptionsValid_  = true;
        lastDlssMode_      = modeKey;
        lastDlssPreset_    = effectivePresetU32;
        lastDlssOutW_      = outputWidth;
        lastDlssOutH_      = outputHeight;
        lastDlssAutoExp_   = settings.dlssAutoExposure;
        lastDlssSharpness_ = settings.dlssSharpness;
    }

    sl::Extent renderExt{ 0, 0, renderWidth, renderHeight };
    sl::Extent outputExt{ 0, 0, outputWidth, outputHeight };

    sl::Resource resInColor  = MakeD3D12TexResource(inputColor,  inputColorState,  renderWidth, renderHeight, DXGI_FORMAT_R16G16B16A16_FLOAT);
    sl::Resource resOutColor = MakeD3D12TexResource(outputColor, outputColorState, outputWidth, outputHeight, DXGI_FORMAT_R16G16B16A16_FLOAT);
    sl::Resource resDepth    = MakeD3D12TexResource(depthTex,    depthState,       renderWidth, renderHeight, DXGI_FORMAT_R32_FLOAT);
    sl::Resource resMVec     = MakeD3D12TexResource(mvecTex,     mvecState,        renderWidth, renderHeight, DXGI_FORMAT_R16G16_FLOAT);

    // Use eValidUntilEvaluate for all 4 DLSS SR inputs so Streamline reads/writes our textures
    // directly in-place with zero per-frame cloning (PrepareFrameGeneration tags Depth/MVec as
    // eValidUntilPresent right after whenever FG is actually active!).
    sl::ResourceTag tags[4] = {
        sl::ResourceTag(&resInColor,  sl::kBufferTypeScalingInputColor,  sl::ResourceLifecycle::eValidUntilEvaluate, &renderExt),
        sl::ResourceTag(&resOutColor, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &outputExt),
        sl::ResourceTag(&resDepth,    sl::kBufferTypeDepth,              sl::ResourceLifecycle::eValidUntilEvaluate, &renderExt),
        sl::ResourceTag(&resMVec,     sl::kBufferTypeMotionVectors,      sl::ResourceLifecycle::eValidUntilEvaluate, &renderExt),
    };

    if (fnSetTagForFrame_(*frameToken_, viewport_, tags, 4, cmdList) != sl::Result::eOk) {
        return false;
    }

    const sl::BaseStructure* inputs[1] = { &viewport_ };
    const sl::Result evalRes = fnEvaluateFeature_(sl::kFeatureDLSS, *frameToken_, inputs, 1, cmdList);
    if (evalRes != sl::Result::eOk) {
        static bool s_loggedEvalErr = false;
        if (!s_loggedEvalErr) {
            s_loggedEvalErr = true;
            G2_LOG_WARN("slEvaluateFeature(DLSS) failed: res=%d", static_cast<int>(evalRes));
        }
        return false;
    }

    caps_.dlssActive = true;
    return true;
}

void StreamlineEngine::PrepareFrameGeneration(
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
    bool gameFocused) {
    caps_.dlssgActive = false;
    caps_.dlssgActiveMultiplier = 1;

    if (!caps_.dlssgSupported || !fnDLSSGSetOptions_ || !frameToken_) {
        return;
    }

    const auto fgMode = static_cast<ipc::FrameGenMode>(settings.frameGenMode);
    const bool enableFg = dlssgAllowThisFrame_ && (fgMode != ipc::FrameGenMode::Off) && gameFocused;

    sl::DLSSGOptions opt{};
    const uint32_t desiredGen = std::clamp(
        settings.frameGenMultiplier > 1 ? (settings.frameGenMultiplier - 1u) : 1u,
        1u,
        std::max(1u, caps_.dlssgMaxGeneratedFrames));

    if (!enableFg) {
        opt.mode = sl::DLSSGMode::eOff;
        opt.numFramesToGenerate = 1;
        // Release stale optical-flow / swapchain history cleanly when turned Off or flushing multiplier
        // (avoids Streamline getting stuck in inactive state when toggled Off -> On via F9!)
        opt.flags = static_cast<sl::DLSSGFlags>(0);
    } else {
        if (fgMode == ipc::FrameGenMode::Auto) {
            opt.mode = sl::DLSSGMode::eAuto;
        } else if (fgMode == ipc::FrameGenMode::Dynamic) {
            opt.mode = sl::DLSSGMode::eDynamic;
        } else {
            opt.mode = sl::DLSSGMode::eOn;
        }
        opt.numFramesToGenerate = desiredGen;
        // Omit eEnableFullscreenMenuDetection so standing still in Gothic 2 never falsely pauses FG!
        opt.flags = static_cast<sl::DLSSGFlags>(0);
    }

    opt.numBackBuffers = backbufferCount;
    opt.mvecDepthWidth = renderWidth;
    opt.mvecDepthHeight = renderHeight;
    opt.colorWidth = outputWidth;
    opt.colorHeight = outputHeight;
    opt.colorBufferFormat = static_cast<uint32_t>(backbufferFormat);
    opt.mvecBufferFormat = static_cast<uint32_t>(DXGI_FORMAT_R16G16_FLOAT);
    opt.depthBufferFormat = static_cast<uint32_t>(DXGI_FORMAT_R32_FLOAT);
    opt.hudLessBufferFormat = static_cast<uint32_t>(backbufferFormat);
    opt.uiBufferFormat = uiOverlayTex ? static_cast<uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM) : 0u;

    const sl::Result setRes = fnDLSSGSetOptions_(viewport_, opt);
    if (setRes != sl::Result::eOk) {
        G2_LOG_WARN("slDLSSGSetOptions(mode=%u, gen=%u) failed: res=%d",
            static_cast<unsigned>(opt.mode), opt.numFramesToGenerate, static_cast<int>(setRes));
    }

    if (!enableFg) {
        wasDlssgActive_ = false;
        return;
    }

    sl::Extent renderExt{ 0, 0, renderWidth, renderHeight };
    sl::Extent outputExt{ 0, 0, outputWidth, outputHeight };

    sl::Resource resDepth   = MakeD3D12TexResource(depthTex,      depthState,   renderWidth, renderHeight, DXGI_FORMAT_R32_FLOAT);
    sl::Resource resMVec    = MakeD3D12TexResource(mvecTex,       mvecState,    renderWidth, renderHeight, DXGI_FORMAT_R16G16_FLOAT);
    sl::Resource resHudless = MakeD3D12TexResource(hudlessHdrTex, hudlessState, outputWidth, outputHeight, backbufferFormat);
    sl::Resource resUi      = MakeD3D12TexResource(uiOverlayTex,  uiState,      outputWidth, outputHeight, DXGI_FORMAT_R8G8B8A8_UNORM);

    std::vector<sl::ResourceTag> tags;
    tags.reserve(4);
    tags.emplace_back(&resDepth,   sl::kBufferTypeDepth,         sl::ResourceLifecycle::eValidUntilPresent, &renderExt);
    tags.emplace_back(&resMVec,    sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &renderExt);
    if (hudlessHdrTex) {
        tags.emplace_back(&resHudless, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent, &outputExt);
    }
    if (uiOverlayTex) {
        tags.emplace_back(&resUi, sl::kBufferTypeUIColorAndAlpha, sl::ResourceLifecycle::eValidUntilPresent, &outputExt);
    }

    fnSetTagForFrame_(*frameToken_, viewport_, tags.data(), static_cast<uint32_t>(tags.size()), cmdList);

    caps_.dlssgActive = (setRes == sl::Result::eOk);
    caps_.dlssgActiveMultiplier = caps_.dlssgActive ? (1u + desiredGen) : 1u;
    if (caps_.dlssgActive) {
        lastAppliedNumGenFrames_ = desiredGen;
        wasDlssgActive_ = true;
    }

    if (fnDLSSGGetState_) {
        sl::DLSSGState state{};
        if (fnDLSSGGetState_(viewport_, state, nullptr) == sl::Result::eOk) {
            if (state.numFramesToGenerateMax >= 1u) {
                caps_.dlssgMaxGeneratedFrames = state.numFramesToGenerateMax;
            }
            if (state.status == sl::DLSSGStatus::eOk && state.numFramesActuallyPresented >= 1u) {
                caps_.dlssgActiveMultiplier = state.numFramesActuallyPresented;
            } else if (state.status != sl::DLSSGStatus::eOk) {
                static uint32_t s_lastWarnStatus = 0;
                const uint32_t stCode = static_cast<uint32_t>(state.status);
                if (stCode != s_lastWarnStatus) {
                    s_lastWarnStatus = stCode;
                    G2_LOG_WARN("slDLSSGGetState reported status=%u (presented=%u)", stCode, state.numFramesActuallyPresented);
                }
            }
        }
    }
}

void StreamlineEngine::FreeDlssResources() {
    dlssOptionsValid_ = false;
    if (caps_.initialized && fnFreeResources_) {
        fnFreeResources_(sl::kFeatureDLSS, viewport_);
    }
}

void StreamlineEngine::FreeAllResources() {
    dlssOptionsValid_ = false;
    wasDlssgActive_ = false;
    dlssgFlushFrames_ = 0;
    dlssgPostEnableResetFrames_ = 2;
    if (caps_.initialized && fnFreeResources_) {
        fnFreeResources_(sl::kFeatureDLSS, viewport_);
        fnFreeResources_(sl::kFeatureDLSS_G, viewport_);
    }
}

float StreamlineEngine::QueryAveragePcLatencyMs() {
    if (!caps_.reflexSupported || !fnReflexGetState_) {
        return 0.0f;
    }
    sl::ReflexState st{};
    if (fnReflexGetState_(st) != sl::Result::eOk || !st.latencyReportAvailable) {
        return 0.0f;
    }

    double sumUs = 0.0;
    int count = 0;
    for (int i = 0; i < 64; ++i) {
        const auto& r = st.frameReport[i];
        if (r.simStartTime > 0 && r.gpuRenderEndTime > r.simStartTime) {
            const double deltaUs = static_cast<double>(r.gpuRenderEndTime - r.simStartTime);
            if (deltaUs > 100.0 && deltaUs < 500000.0) {
                sumUs += deltaUs;
                ++count;
            }
        }
    }
    return (count > 0) ? static_cast<float>((sumUs / static_cast<double>(count)) * 0.001) : 0.0f;
}

} // namespace g2dlss::host64
