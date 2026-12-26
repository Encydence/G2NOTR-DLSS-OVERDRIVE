#pragma once

#include "g2_dlss_api.h"
#include "bridge32/d3d11_motion_vectors.h"
#include "bridge32/d3d11_shared_ring.h"
#include "bridge32/host_launcher.h"
#include "shared/ipc_protocol.h"

#include <d3d11_4.h>
#include <wrl/client.h>
#include <mutex>
#include <string>

namespace g2dlss::bridge32 {

class BridgeCore {
public:
    static BridgeCore& Instance();

    void SetModuleHandle(HMODULE hMod);

    bool Initialize(
        ID3D11Device* device,
        ID3D11DeviceContext* context,
        HWND gameHwnd,
        uint32_t outputWidth,
        uint32_t outputHeight);

    void Shutdown();
    bool Resize(uint32_t outputWidth, uint32_t outputHeight);

    bool BeginFrame(
        uint64_t frameIndex,
        uint32_t* outRenderWidth,
        uint32_t* outRenderHeight,
        float* outJitterX,
        float* outJitterY);

    void ApplyProjectionJitter(float* projMatrixRowMajor16, uint32_t renderWidth, uint32_t renderHeight);

    bool SubmitFrame(const G2DLSS_FrameSubmitInfo* info);
    bool GetTelemetry(G2DLSS_Telemetry* outTelemetry) const;
    bool GetMenuSettings(G2DLSS_MenuSettings* outSettings) const;
    bool ApplyMenuSettings(const G2DLSS_MenuSettings* inSettings);
    bool IsActive() const;

private:
    BridgeCore() = default;
    ~BridgeCore();

    bool ConfigureHostSurfaces(uint32_t renderW, uint32_t renderH, uint32_t outputW, uint32_t outputH);
    std::wstring GetModuleDirectory() const;
    std::wstring GetGameExeDirectory() const;
    std::wstring ResolveModAssetDir(const std::wstring& filename) const;

    mutable std::mutex mutex_;
    HMODULE moduleHandle_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    HWND gameHwnd_ = nullptr;

    HostLauncher host_;
    D3D11SharedRing sharedRing_;
    D3D11MotionVectorPass motionVectorPass_;

    uint32_t lastActiveDlssPreset_ = static_cast<uint32_t>(ipc::DlssMode::Quality);
    uint32_t lastHdrColorSpace_ = 0; // 0 = HDR10 (PQ), 1 = scRGB

    uint32_t outputWidth_ = 0;
    uint32_t outputHeight_ = 0;
    uint32_t renderWidth_ = 0;
    uint32_t renderHeight_ = 0;
    uint32_t desiredRenderWidth_ = 0;
    uint32_t desiredRenderHeight_ = 0;
    uint32_t ringIndex_ = 0;
    uint32_t configRevision_ = 1;

    float curJitterX_ = 0.0f;
    float curJitterY_ = 0.0f;

    bool hasPrevCamera_ = false;
    ipc::Float4x4 prevView_{};
    ipc::Float4x4 prevProj_{};
    ipc::Float4x4 prevViewProj_{};
    ipc::Float3 prevCameraPos_{};
    ipc::Float3 prevCameraFwd_{0.0f, 0.0f, 1.0f, 0.0f};
    bool cursorClipped_ = false;
    RECT lastClipRect_{};
    bool active_ = false;
};

} // namespace g2dlss::bridge32
