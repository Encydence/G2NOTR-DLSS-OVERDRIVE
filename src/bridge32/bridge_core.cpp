#include "bridge32/bridge_core.h"
#include "shared/camera_math.h"
#include "shared/config.h"
#include "shared/logger.h"

#include <cstring>
#include <algorithm>

namespace g2dlss::bridge32 {

BridgeCore& BridgeCore::Instance() {
    static BridgeCore instance;
    return instance;
}

BridgeCore::~BridgeCore() {
    Shutdown();
}

void BridgeCore::SetModuleHandle(HMODULE hMod) {
    moduleHandle_ = hMod;
}

std::wstring BridgeCore::GetModuleDirectory() const {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(moduleHandle_, path, MAX_PATH);
    std::wstring full(path);
    const size_t slash = full.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? full.substr(0, slash) : L".";
}

std::wstring BridgeCore::GetGameExeDirectory() const {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring full(path);
    const size_t slash = full.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? full.substr(0, slash) : L".";
}

std::wstring BridgeCore::ResolveModAssetDir(const std::wstring& filename) const {
    const std::wstring modDir = GetModuleDirectory();
    const std::wstring exeDir = GetGameExeDirectory();

    const std::wstring dirs[4] = {
        modDir,
        exeDir,
        modDir + L"\\GD3D11",
        exeDir + L"\\GD3D11"
    };

    for (const auto& dir : dirs) {
        if (GetFileAttributesW((dir + L"\\" + filename).c_str()) != INVALID_FILE_ATTRIBUTES) {
            return dir;
        }
    }
    return modDir;
}

bool BridgeCore::Initialize(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    HWND gameHwnd,
    uint32_t outputWidth,
    uint32_t outputHeight) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (active_) {
        return true;
    }

    const std::wstring modDir = GetModuleDirectory();
    const std::wstring iniDir = ResolveModAssetDir(L"G2NOTR_DLSS_OVERDRIVE.ini");
    Logger::Instance().Initialize(modDir + L"\\G2NOTR_DLSS_Bridge32.log", "Overdrive32", LogLevel::Info);
    ConfigManager::Instance().Load(iniDir + L"\\G2NOTR_DLSS_OVERDRIVE.ini");

    const auto& cfg = ConfigManager::Instance().Get();
    if (cfg.verboseLogging) {
        Logger::Instance().SetMinLevel(LogLevel::Debug);
    }

    // Remember initial active DLSS preset & HDR color space for the in-game Options menu
    if (cfg.settings.dlssMode >= 1u && cfg.settings.dlssMode <= 5u) {
        lastActiveDlssPreset_ = cfg.settings.dlssMode;
    }
    if (cfg.settings.hdr.outputMode == static_cast<uint32_t>(ipc::HdrOutputMode::scRGB_FP16)) {
        lastHdrColorSpace_ = 1u;
    } else if (cfg.settings.hdr.outputMode == static_cast<uint32_t>(ipc::HdrOutputMode::HDR10_PQ)) {
        lastHdrColorSpace_ = 0u;
    }

    if (!cfg.enableStreamlineHost) {
        G2_LOG_INFO("EnableMod=0 in G2NOTR_DLSS_OVERDRIVE.ini; running in passthrough mode.");
        return false;
    }

    if (!device || !context || !gameHwnd || outputWidth == 0 || outputHeight == 0) {
        G2_LOG_ERROR("Invalid Initialize arguments (dev=%p, ctx=%p, hwnd=%p, %ux%u)",
            device, context, gameHwnd, outputWidth, outputHeight);
        return false;
    }

    device_ = device;
    context_ = context;
    gameHwnd_ = gameHwnd;
    outputWidth_ = outputWidth;
    outputHeight_ = outputHeight;

    if (!motionVectorPass_.Initialize(device_.Get())) {
        G2_LOG_ERROR("Failed to initialize D3D11MotionVectorPass");
        return false;
    }

    const std::wstring hostDir = ResolveModAssetDir(cfg.hostExecutable);
    if (!host_.Start(hostDir, cfg.hostExecutable)) {
        G2_LOG_ERROR("Failed to launch 64-bit Streamline host (%ls) from %ls",
            cfg.hostExecutable.c_str(), hostDir.c_str());
        motionVectorPass_.Shutdown();
        return false;
    }

    // Initialize shared ring at full output size initially (matches GD3D11 default buffer size;
    // SubmitFrame dynamically adapts if GD3D11 scales its 3D viewport down for DLSS SR).
    renderWidth_ = outputWidth_;
    renderHeight_ = outputHeight_;
    math::ComputeDefaultDlssRenderSize(
        static_cast<ipc::DlssMode>(cfg.settings.dlssMode),
        outputWidth_, outputHeight_,
        desiredRenderWidth_, desiredRenderHeight_);

    if (!ConfigureHostSurfaces(renderWidth_, renderHeight_, outputWidth_, outputHeight_)) {
        G2_LOG_ERROR("Initial ConfigureHostSurfaces failed");
        host_.Stop();
        motionVectorPass_.Shutdown();
        return false;
    }

    if (auto* shm = host_.SharedMem()) {
        if (shm->telemetry.optimalRenderWidth >= 64 && shm->telemetry.optimalRenderHeight >= 64) {
            desiredRenderWidth_ = shm->telemetry.optimalRenderWidth;
            desiredRenderHeight_ = shm->telemetry.optimalRenderHeight;
        }
    }

    hasPrevCamera_ = false;
    active_ = true;
    G2_LOG_INFO("BridgeCore initialized successfully (render=%ux%u -> output=%ux%u)",
        renderWidth_, renderHeight_, outputWidth_, outputHeight_);
    return true;
}

bool BridgeCore::ConfigureHostSurfaces(
    uint32_t renderW,
    uint32_t renderH,
    uint32_t outputW,
    uint32_t outputH) {
    if (!sharedRing_.EnsureDimensions(
            device_.Get(), context_.Get(), host_.SessionPrefix(),
            renderW, renderH, outputW, outputH)) {
        return false;
    }

    auto* shm = host_.SharedMem();
    if (!shm) {
        return false;
    }

    shm->settings = ConfigManager::Instance().Get().settings;
    shm->configRevision = configRevision_;

    const LUID luid = sharedRing_.GetAdapterLuid();
    shm->surface.renderWidth = renderW;
    shm->surface.renderHeight = renderH;
    shm->surface.outputWidth = outputW;
    shm->surface.outputHeight = outputH;
    shm->surface.colorFormat = static_cast<uint32_t>(DXGI_FORMAT_R16G16B16A16_FLOAT);
    shm->surface.depthFormat = static_cast<uint32_t>(DXGI_FORMAT_R32_FLOAT);
    shm->surface.mvecFormat = static_cast<uint32_t>(DXGI_FORMAT_R16G16_FLOAT);
    shm->surface.uiFormat = static_cast<uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM);
    shm->surface.adapterLuidLow = static_cast<uint64_t>(luid.LowPart);
    shm->surface.adapterLuidHigh = static_cast<int64_t>(luid.HighPart);
    shm->surface.gameHwnd = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(gameHwnd_));
    shm->surface.ringSlots = ipc::kRingBufferCount;
    shm->surface.generationId = sharedRing_.GetGenerationId();

    return host_.SendCommandAndWait(ipc::HostCommand::Configure, 15000);
}

void BridgeCore::Shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ && !device_) {
        return;
    }
    G2_LOG_INFO("BridgeCore shutting down...");
    if (cursorClipped_) {
        ClipCursor(nullptr);
        cursorClipped_ = false;
    }
    active_ = false;
    host_.Stop();
    sharedRing_.Shutdown();
    motionVectorPass_.Shutdown();
    context_.Reset();
    device_.Reset();
    gameHwnd_ = nullptr;
    Logger::Instance().Shutdown();
}

bool BridgeCore::Resize(uint32_t outputWidth, uint32_t outputHeight) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || outputWidth == 0 || outputHeight == 0) {
        return false;
    }
    if (outputWidth == outputWidth_ && outputHeight == outputHeight_) {
        return true;
    }

    outputWidth_ = outputWidth;
    outputHeight_ = outputHeight;
    math::ComputeDefaultDlssRenderSize(
        static_cast<ipc::DlssMode>(ConfigManager::Instance().Get().settings.dlssMode),
        outputWidth_, outputHeight_,
        desiredRenderWidth_, desiredRenderHeight_);
    renderWidth_ = desiredRenderWidth_;
    renderHeight_ = desiredRenderHeight_;

    hasPrevCamera_ = false;
    const bool ok = ConfigureHostSurfaces(renderWidth_, renderHeight_, outputWidth_, outputHeight_);
    if (ok) {
        if (auto* shm = host_.SharedMem()) {
            if (shm->telemetry.optimalRenderWidth >= 64 && shm->telemetry.optimalRenderHeight >= 64 &&
                shm->telemetry.optimalRenderWidth <= outputWidth_ && shm->telemetry.optimalRenderHeight <= outputHeight_) {
                desiredRenderWidth_ = shm->telemetry.optimalRenderWidth;
                desiredRenderHeight_ = shm->telemetry.optimalRenderHeight;
            }
        }
    }
    return ok;
}

bool BridgeCore::BeginFrame(
    uint64_t frameIndex,
    uint32_t* outRenderWidth,
    uint32_t* outRenderHeight,
    float* outJitterX,
    float* outJitterY) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || !host_.IsHostAlive()) {
        if (outRenderWidth) *outRenderWidth = outputWidth_;
        if (outRenderHeight) *outRenderHeight = outputHeight_;
        if (outJitterX) *outJitterX = 0.0f;
        if (outJitterY) *outJitterY = 0.0f;
        return false;
    }

    auto* shm = host_.SharedMem();
    const bool gameFocused = (GetForegroundWindow() == gameHwnd_) && !IsIconic(gameHwnd_);

    // Confine mouse cursor ONLY on focus/rect transitions (never call ClipCursor 200x/sec,
    // which causes micro-stutters with GRawInput mouse panning).
    if (gameFocused && gameHwnd_) {
        RECT cr{};
        if (GetClientRect(gameHwnd_, &cr)) {
            POINT tl{ cr.left, cr.top };
            POINT br{ cr.right, cr.bottom };
            ClientToScreen(gameHwnd_, &tl);
            ClientToScreen(gameHwnd_, &br);
            RECT clip{ tl.x, tl.y, br.x, br.y };
            const bool rectChanged = !cursorClipped_ ||
                clip.left != lastClipRect_.left || clip.top != lastClipRect_.top ||
                clip.right != lastClipRect_.right || clip.bottom != lastClipRect_.bottom;
            if (rectChanged) {
                ClipCursor(&clip);
                lastClipRect_ = clip;
                cursorClipped_ = true;
            }
        }
    } else if (cursorClipped_) {
        ClipCursor(nullptr);
        cursorClipped_ = false;
    }

    shm->frameIndex = frameIndex;
    shm->gameFocused = gameFocused ? 1u : 0u;

    // Trigger NVIDIA Reflex Sleep + PCL SimulationStart + fresh Streamline optimal DLSS resolution query
    host_.SendCommandAndWait(ipc::HostCommand::BeginFrame, 500);

    // Adopt Streamline's exact optimal render resolution (already updated for any F5 mode change!)
    if (shm->telemetry.optimalRenderWidth >= 64 && shm->telemetry.optimalRenderHeight >= 64 &&
        shm->telemetry.optimalRenderWidth <= outputWidth_ && shm->telemetry.optimalRenderHeight <= outputHeight_) {
        desiredRenderWidth_ = shm->telemetry.optimalRenderWidth;
        desiredRenderHeight_ = shm->telemetry.optimalRenderHeight;
    }

    // Compute Halton(2,3) camera jitter only when DLSS / DLAA is enabled
    const auto dlssMode = static_cast<ipc::DlssMode>(shm->settings.dlssMode);
    if (dlssMode != ipc::DlssMode::Off) {
        math::ComputeHaltonJitter(frameIndex, desiredRenderWidth_, outputWidth_, curJitterX_, curJitterY_);
    } else {
        curJitterX_ = 0.0f;
        curJitterY_ = 0.0f;
    }

    if (outRenderWidth) *outRenderWidth = desiredRenderWidth_;
    if (outRenderHeight) *outRenderHeight = desiredRenderHeight_;
    if (outJitterX) *outJitterX = curJitterX_;
    if (outJitterY) *outJitterY = curJitterY_;
    return true;
}

void BridgeCore::ApplyProjectionJitter(float* projMatrixRowMajor16, uint32_t renderWidth, uint32_t renderHeight) {
    if (!projMatrixRowMajor16 || renderWidth == 0 || renderHeight == 0) {
        return;
    }
    if (curJitterX_ == 0.0f && curJitterY_ == 0.0f) {
        return;
    }
    ipc::Float4x4 proj{};
    std::memcpy(proj.m, projMatrixRowMajor16, sizeof(proj.m));
    const auto jittered = math::ApplyProjectionJitterAuto(proj, curJitterX_, curJitterY_, renderWidth, renderHeight);
    std::memcpy(projMatrixRowMajor16, jittered.m, sizeof(jittered.m));
}

bool BridgeCore::SubmitFrame(const G2DLSS_FrameSubmitInfo* info) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || !info || !info->sceneHdrColor || !info->depthTexture || !host_.IsHostAlive()) {
        return false;
    }

    // Ensure shared ring matches actual incoming scene texture size
    D3D11_TEXTURE2D_DESC sceneDesc{};
    info->sceneHdrColor->GetDesc(&sceneDesc);
    if (sceneDesc.Width != renderWidth_ || sceneDesc.Height != renderHeight_) {
        renderWidth_ = sceneDesc.Width;
        renderHeight_ = sceneDesc.Height;
        hasPrevCamera_ = false;
        if (!ConfigureHostSurfaces(renderWidth_, renderHeight_, outputWidth_, outputHeight_)) {
            return false;
        }
    }

    auto* shm = host_.SharedMem();
    auto& cam = shm->camera;

    std::memcpy(cam.viewMatrix.m, info->viewMatrix, sizeof(cam.viewMatrix.m));
    std::memcpy(cam.projMatrixUnjittered.m, info->projMatrixUnjittered, sizeof(cam.projMatrixUnjittered.m));

    // Auto-normalize view and projection matrices to true row-major DirectXMath convention.
    // SaiyansKing GD3D11 stores GetProjectionMatrix() transposed (column-major) AND uses Reversed-Z!
    const bool viewWasTransposed = math::NormalizeViewToRowMajor(cam.viewMatrix);
    const bool projWasTransposed = math::NormalizeProjToRowMajor(cam.projMatrixUnjittered);

    // Auto-detect Reversed-Z depth from normalized row-major projection matrix:
    //   Standard-Z LH: _33 = +far/(far-near) (~1.0), _43 = -near*far/(far-near) (< 0)
    //   Reversed-Z LH: _33 = -near/(far-near) (~0.0), _43 = +near*far/(far-near) (> 0)
    const float p33 = cam.projMatrixUnjittered.m[10];
    const float p43 = cam.projMatrixUnjittered.m[14];
    const bool detectedReversedZ = (p33 <= 0.05f && p43 > 0.0f);
    const bool depthInverted = detectedReversedZ || (info->depthInverted != 0);

    float normNear = info->nearPlane > 0.0f ? info->nearPlane : 25.0f;
    float normFar  = info->farPlane > normNear ? info->farPlane : 100000.0f;
    if (detectedReversedZ) {
        if (std::fabs(p33) > 1e-6f) {
            const float estFar  = p43 / std::fabs(p33);
            const float estNear = p43 / (1.0f - p33);
            if (estNear > 0.01f && estFar > estNear) {
                normNear = estNear;
                normFar  = estFar;
            }
        } else {
            normNear = p43;
            normFar  = 100000.0f;
        }
    } else if (std::fabs(p33) > 1e-5f && std::fabs(p33 - 1.0f) > 1e-6f) {
        const float estNear = -p43 / p33;
        const float estFar  = -p43 / (p33 - 1.0f);
        if (estNear > 0.01f && estFar > estNear) {
            normNear = estNear;
            normFar  = estFar;
        }
    }

    static bool s_loggedCameraMatrices = false;
    if (!s_loggedCameraMatrices && info->resetHistory == 0) {
        s_loggedCameraMatrices = true;
        D3D11_TEXTURE2D_DESC dDesc{};
        info->depthTexture->GetDesc(&dDesc);
        G2_LOG_INFO("First 3D Camera (viewT=%d, projT=%d, revZ=%d, near=%.2f, far=%.0f, depthFmt=%u %ux%u msaa=%u): pos=(%.1f,%.1f,%.1f) proj=(%.3f,%.3f,%.5f,%.3f | %.3f,%.3f)",
            viewWasTransposed ? 1 : 0, projWasTransposed ? 1 : 0, depthInverted ? 1 : 0, normNear, normFar,
            static_cast<unsigned>(dDesc.Format), dDesc.Width, dDesc.Height, dDesc.SampleDesc.Count,
            info->cameraPos[0], info->cameraPos[1], info->cameraPos[2],
            cam.projMatrixUnjittered.m[0], cam.projMatrixUnjittered.m[5],
            cam.projMatrixUnjittered.m[10], cam.projMatrixUnjittered.m[11],
            cam.projMatrixUnjittered.m[14], cam.projMatrixUnjittered.m[15]);
    }

    cam.viewProjUnjittered = math::MultiplyRowMajor(cam.viewMatrix, cam.projMatrixUnjittered);

    // Derive camera basis vectors & vfov from the normalized row-major matrices
    cam.cameraPos     = { info->cameraPos[0], info->cameraPos[1], info->cameraPos[2], 0.0f };
    cam.cameraRight   = { cam.viewMatrix.m[0], cam.viewMatrix.m[4], cam.viewMatrix.m[8],  0.0f };
    cam.cameraUp      = { cam.viewMatrix.m[1], cam.viewMatrix.m[5], cam.viewMatrix.m[9],  0.0f };
    cam.cameraForward = { cam.viewMatrix.m[2], cam.viewMatrix.m[6], cam.viewMatrix.m[10], 0.0f };

    const float normVfov = (std::fabs(cam.projMatrixUnjittered.m[5]) > 1e-4f)
        ? (2.0f * std::atan(1.0f / std::fabs(cam.projMatrixUnjittered.m[5])))
        : (info->fovVerticalRad > 0.05f ? info->fovVerticalRad : 1.134464f);

    cam.nearPlane = normNear;
    cam.farPlane = normFar;
    cam.fovVerticalRad = normVfov;
    shm->worldActive = (info->resetHistory == 0) ? 1u : 0u;
    cam.aspectRatio = (outputHeight_ > 0) ? (static_cast<float>(outputWidth_) / static_cast<float>(outputHeight_)) : (16.0f / 9.0f);
    cam.jitterOffsetX = curJitterX_;
    cam.jitterOffsetY = curJitterY_;
    cam.mvScaleX = 1.0f; // Motion vectors are already written in normalized UV [-1, 1] space
    cam.mvScaleY = 1.0f;
    cam.depthInverted = depthInverted ? 1u : 0u;
    cam.mvJittered = 0u;

    bool reset = (info->resetHistory != 0) || !hasPrevCamera_;
    if (hasPrevCamera_ && math::ShouldResetTemporalHistory(prevCameraPos_, cam.cameraPos, prevCameraFwd_, cam.cameraForward)) {
        reset = true;
    }
    cam.resetHistory = reset ? 1u : 0u;

    if (reset) {
        prevView_ = cam.viewMatrix;
        prevProj_ = cam.projMatrixUnjittered;
        prevViewProj_ = cam.viewProjUnjittered;
    }
    cam.prevViewProjUnjittered = prevViewProj_;

    // Compute ClipToPrevClip & PrevClipToClip in 64-bit double precision so large Gothic 2
    // world coordinates (~30,000 cm) + Reversed-Z near=1, far=64000 suffer zero cancellation!
    math::ComputeReprojectionMatricesDouble(
        cam.viewMatrix,
        cam.projMatrixUnjittered,
        prevView_,
        prevProj_,
        cam.clipToPrevClip,
        cam.prevClipToClip);

    // Populate current triple-buffered shared ring slot
    const uint32_t slotIdx = ringIndex_ % ipc::kRingBufferCount;
    ++ringIndex_;
    auto& slot = sharedRing_.GetSlot(slotIdx);

    if (!motionVectorPass_.Execute(
            device_.Get(),
            context_.Get(),
            info->sceneHdrColor,
            info->depthTexture,
            info->optionalObjectVelocity,
            slot.colorTex.Get(),
            slot.depthTex.Get(),
            slot.mvecTex.Get(),
            cam.clipToPrevClip,
            renderWidth_,
            renderHeight_,
            depthInverted,
            info->inputIsLinearHdr != 0)) {
        return false;
    }

    if (info->uiOverlayTexture) {
        D3D11_TEXTURE2D_DESC uiDesc{};
        info->uiOverlayTexture->GetDesc(&uiDesc);
        if (uiDesc.Width == outputWidth_ && uiDesc.Height == outputHeight_) {
            context_->CopyResource(slot.uiTex.Get(), info->uiOverlayTexture);
            cam.hasUiTexture = 1u;
        } else {
            cam.hasUiTexture = 0u;
        }
    } else {
        cam.hasUiTexture = 0u;
    }

    // Signal WDDM shared GPU fence and notify 64-bit host (zero CPU wait on GPU!)
    const uint64_t signaledFence = sharedRing_.SignalGpuFence(context_.Get());
    shm->activeRingSlot = slotIdx;
    shm->frameIndex = info->frameIndex;
    shm->fenceValue = signaledFence;
    shm->settings.hdr.inputIsLinearHDR = info->inputIsLinearHdr ? 1u : 0u;

    prevView_ = cam.viewMatrix;
    prevProj_ = cam.projMatrixUnjittered;
    prevViewProj_ = cam.viewProjUnjittered;
    prevCameraPos_ = cam.cameraPos;
    prevCameraFwd_ = cam.cameraForward;
    hasPrevCamera_ = true;

    const bool ok = host_.SendCommandAndWait(ipc::HostCommand::SubmitFrame, 2000);
    static bool s_loggedFirstSubmit = false;
    if (!s_loggedFirstSubmit) {
        s_loggedFirstSubmit = true;
        G2_LOG_INFO("First SubmitFrame completed: ok=%d (scene=%ux%u, linearHdr=%u, reset=%u)",
            ok ? 1 : 0, renderWidth_, renderHeight_, info->inputIsLinearHdr, cam.resetHistory);
    }
    return ok;
}

bool BridgeCore::GetTelemetry(G2DLSS_Telemetry* outTelemetry) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!outTelemetry) {
        return false;
    }
    std::memset(outTelemetry, 0, sizeof(*outTelemetry));
    if (!active_ || !host_.SharedMem()) {
        return false;
    }
    const auto& t = host_.SharedMem()->telemetry;
    const auto& h = host_.SharedMem()->settings.hdr;

    outTelemetry->hostConnected = host_.IsHostAlive() ? 1u : 0u;
    outTelemetry->dlssSupported = t.dlssSupported;
    outTelemetry->dlssActive = t.dlssActive;
    outTelemetry->dlssgSupported = t.dlssgSupported;
    outTelemetry->dlssgActive = t.dlssgActive;
    outTelemetry->dlssgMultiplier = t.dlssgActiveMultiplier;
    outTelemetry->reflexSupported = t.reflexSupported;
    outTelemetry->activeHdrMode = t.activeHdrMode;
    outTelemetry->renderWidth = (desiredRenderWidth_ >= 64) ? desiredRenderWidth_ : renderWidth_;
    outTelemetry->renderHeight = (desiredRenderHeight_ >= 64) ? desiredRenderHeight_ : renderHeight_;
    outTelemetry->outputWidth = outputWidth_;
    outTelemetry->outputHeight = outputHeight_;
    outTelemetry->nativeFps = t.nativeFps;
    outTelemetry->presentedFps = t.presentedFps;
    outTelemetry->pcLatencyMs = t.pcLatencyMs;
    outTelemetry->peakLuminanceNits = h.peakLuminanceNits;
    outTelemetry->paperWhiteNits = h.paperWhiteNits;
    outTelemetry->uiBrightnessNits = h.uiBrightnessNits;
    return true;
}

bool BridgeCore::GetMenuSettings(G2DLSS_MenuSettings* outSettings) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!outSettings) {
        return false;
    }
    std::memset(outSettings, 0, sizeof(*outSettings));

    const auto& s = ConfigManager::Instance().Get().settings;
    const auto& h = s.hdr;

    outSettings->dlssEnabled = (s.dlssMode != static_cast<uint32_t>(ipc::DlssMode::Off)) ? 1u : 0u;
    outSettings->dlssPresetMode = (s.dlssMode >= 1u && s.dlssMode <= 5u) ? s.dlssMode : lastActiveDlssPreset_;
    if (s.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetK)) {
        outSettings->dlssModel = 0u; // K
    } else if (s.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetL)) {
        outSettings->dlssModel = 2u; // L
    } else {
        outSettings->dlssModel = 1u; // M (default)
    }
    outSettings->fgEnabled = (s.frameGenMode != static_cast<uint32_t>(ipc::FrameGenMode::Off)) ? 1u : 0u;
    outSettings->fgMultiplier = std::clamp(s.frameGenMultiplier, 2u, 6u);
    outSettings->reflexMode = std::clamp(s.reflexMode, 0u, 2u);
    if (outSettings->fgEnabled && outSettings->reflexMode == 0u) {
        outSettings->reflexMode = 1u;
    }

    outSettings->hdrEnabled = (h.outputMode != static_cast<uint32_t>(ipc::HdrOutputMode::Off_SDR)) ? 1u : 0u;
    if (h.outputMode == static_cast<uint32_t>(ipc::HdrOutputMode::scRGB_FP16)) {
        outSettings->hdrColorSpace = 1u;
    } else if (h.outputMode == static_cast<uint32_t>(ipc::HdrOutputMode::HDR10_PQ)) {
        outSettings->hdrColorSpace = 0u;
    } else {
        outSettings->hdrColorSpace = lastHdrColorSpace_;
    }

    outSettings->peakBrightnessNits = std::clamp(h.peakLuminanceNits, 0.0f, 2000.0f);
    outSettings->gameBrightnessNits = std::clamp(h.paperWhiteNits, 0.0f, 2000.0f);
    outSettings->hdrToneMapper = std::clamp(h.toneMapper, 0u, 1u);

    outSettings->maxFgMultiplier = 2u;
    outSettings->dlssSupported = 1u;
    outSettings->fgSupported = 1u;
    outSettings->hdrSupported = 1u;
    outSettings->edidPeakNits = 1000.0f;

    if (active_ && host_.SharedMem()) {
        const auto& t = host_.SharedMem()->telemetry;
        outSettings->maxFgMultiplier = std::clamp(t.dlssgMaxGeneratedFrames + 1u, 2u, 6u);
        outSettings->dlssSupported = t.dlssSupported;
        outSettings->fgSupported = t.dlssgSupported;
        outSettings->hdrSupported = t.monitorSupportsHdr;
        outSettings->edidPeakNits = (t.displayMaxLuminanceNits > 100.0f) ? t.displayMaxLuminanceNits : 1000.0f;
    }
    return true;
}

bool BridgeCore::ApplyMenuSettings(const G2DLSS_MenuSettings* inSettings) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!inSettings) {
        return false;
    }

    auto& cfgMgr = ConfigManager::Instance();
    auto& s = cfgMgr.Mutable().settings;
    auto& h = s.hdr;

    const uint32_t presetMode = std::clamp(inSettings->dlssPresetMode, 1u, 5u);
    lastActiveDlssPreset_ = presetMode;
    s.dlssMode = inSettings->dlssEnabled ? presetMode : static_cast<uint32_t>(ipc::DlssMode::Off);
    if (inSettings->dlssModel == 0u) {
        s.dlssPreset = static_cast<uint32_t>(ipc::DlssPreset::PresetK);
    } else if (inSettings->dlssModel == 2u) {
        s.dlssPreset = static_cast<uint32_t>(ipc::DlssPreset::PresetL);
    } else {
        s.dlssPreset = static_cast<uint32_t>(ipc::DlssPreset::PresetM);
    }

    const uint32_t maxFg = (active_ && host_.SharedMem())
        ? std::clamp(host_.SharedMem()->telemetry.dlssgMaxGeneratedFrames + 1u, 2u, 6u)
        : 6u;
    s.frameGenMode = inSettings->fgEnabled
        ? static_cast<uint32_t>(ipc::FrameGenMode::On)
        : static_cast<uint32_t>(ipc::FrameGenMode::Off);
    s.frameGenMultiplier = std::clamp(inSettings->fgMultiplier, 2u, maxFg);

    uint32_t reflex = std::clamp(inSettings->reflexMode, 0u, 2u);
    if (inSettings->fgEnabled && reflex == 0u) {
        reflex = static_cast<uint32_t>(ipc::ReflexMode::LowLatency);
    }
    s.reflexMode = reflex;

    lastHdrColorSpace_ = (inSettings->hdrColorSpace == 1u) ? 1u : 0u;
    if (!inSettings->hdrEnabled) {
        h.outputMode = static_cast<uint32_t>(ipc::HdrOutputMode::Off_SDR);
    } else {
        h.outputMode = (lastHdrColorSpace_ == 1u)
            ? static_cast<uint32_t>(ipc::HdrOutputMode::scRGB_FP16)
            : static_cast<uint32_t>(ipc::HdrOutputMode::HDR10_PQ);
    }

    h.peakLuminanceNits = std::clamp(inSettings->peakBrightnessNits, 0.0f, 2000.0f);
    h.paperWhiteNits    = std::clamp(inSettings->gameBrightnessNits, 0.0f, 2000.0f);
    h.uiBrightnessNits  = h.paperWhiteNits;
    h.toneMapper        = std::clamp(inSettings->hdrToneMapper, 0u, 1u);

    s.osdEnabled = 0u;
    s.osdPinned = 0u;

    cfgMgr.Save();

    if (active_ && host_.SharedMem()) {
        auto* shm = host_.SharedMem();
        ++configRevision_;
        shm->settings = s;
        shm->configRevision = configRevision_;

        math::ComputeDefaultDlssRenderSize(
            static_cast<ipc::DlssMode>(s.dlssMode),
            outputWidth_, outputHeight_,
            desiredRenderWidth_, desiredRenderHeight_);
    }

    G2_LOG_INFO("[Menu] Applied: DLSS=%s(%s), FG=%s(%ux), Reflex=%s, HDR=%s(%s, Peak=%.0f, Bright=%.0f)",
        ConfigManager::DlssModeToString(static_cast<ipc::DlssMode>(s.dlssMode)),
        ConfigManager::DlssPresetToString(static_cast<ipc::DlssPreset>(s.dlssPreset)),
        ConfigManager::FrameGenModeToString(static_cast<ipc::FrameGenMode>(s.frameGenMode)),
        s.frameGenMultiplier,
        ConfigManager::ReflexModeToString(static_cast<ipc::ReflexMode>(s.reflexMode)),
        ConfigManager::HdrOutputModeToString(static_cast<ipc::HdrOutputMode>(h.outputMode)),
        ConfigManager::HdrToneMapperToString(static_cast<ipc::HdrToneMapper>(h.toneMapper)),
        h.peakLuminanceNits,
        h.paperWhiteNits);
    return true;
}

bool BridgeCore::IsActive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_ && host_.IsHostAlive();
}

} // namespace g2dlss::bridge32
