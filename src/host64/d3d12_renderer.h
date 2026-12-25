#pragma once

#include "host64/hdr_pipeline.h"
#include "host64/streamline_engine.h"
#include "shared/ipc_protocol.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <string>

namespace g2dlss::host64 {

struct ImportedRingSlot {
    Microsoft::WRL::ComPtr<ID3D12Resource> colorTex; // R16G16B16A16_FLOAT (renderW x renderH)
    Microsoft::WRL::ComPtr<ID3D12Resource> depthTex; // R32_FLOAT          (renderW x renderH)
    Microsoft::WRL::ComPtr<ID3D12Resource> mvecTex;  // R16G16_FLOAT       (renderW x renderH)
    Microsoft::WRL::ComPtr<ID3D12Resource> uiTex;    // R8G8B8A8_UNORM     (outputW x outputH)
};

class D3D12Renderer {
public:
    ~D3D12Renderer();

    bool Initialize(const std::wstring& hostDir, const std::wstring& streamlineSubdir);
    void Shutdown();

    // Called on HostCommand::Configure
    bool Configure(
        const std::wstring& sessionPrefix,
        const ipc::SharedSurfaceDesc& surfDesc,
        const ipc::ModSettingsBlock& settings,
        ipc::TelemetryBlock& outTelemetry);

    // Called on HostCommand::BeginFrame
    void BeginFrame(
        uint64_t frameIndex,
        const ipc::ModSettingsBlock& settings,
        bool gameFocused,
        ipc::TelemetryBlock& outTelemetry);

    // Called on HostCommand::SubmitFrame
    bool RenderAndPresent(
        uint32_t ringSlot,
        uint64_t frameFenceValue,
        const ipc::FrameCameraData& camera,
        const ipc::ModSettingsBlock& settings,
        bool gameFocused,
        ipc::TelemetryBlock& outTelemetry);

    void PumpWindowMessages();
    HWND GetPresentHwnd() const { return presentHwnd_; }

private:
    bool CreateDeviceForLuid(LUID targetLuid);
    bool CreateOrUpdatePresentWindow(HWND gameHwnd);
    void SyncPresentWindowToGame(HWND gameHwnd, bool gameFocused);
    bool CreateOrRecreateSwapChain(
        uint32_t width,
        uint32_t height,
        ipc::HdrOutputMode requestedHdrMode,
        const ipc::HdrConfigBlock& hdrCfg);
    bool CreateInternalBuffers(uint32_t outputWidth, uint32_t outputHeight, DXGI_FORMAT swapFormat);
    bool OpenSharedResources(const std::wstring& sessionPrefix, const ipc::SharedSurfaceDesc& surfDesc);
    void RebuildDescriptorsForSlot(uint32_t bbIdx, uint32_t slotIdx, bool useDlssOutput);
    ipc::HdrConfigBlock ResolveEffectiveHdrConfig(const ipc::HdrConfigBlock& cfg) const;
    void ApplyHdrMetadata(const ipc::HdrConfigBlock& hdrCfg);
    void WaitForGpuIdle();

    static constexpr uint32_t kSwapBufferCount = 3;

    StreamlineEngine streamline_;
    HdrPipeline hdrPipeline_;

    Microsoft::WRL::ComPtr<IDXGIFactory6> factory_;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> commandQueue_;
    Microsoft::WRL::ComPtr<IDXGISwapChain4> swapChain_;

    std::array<Microsoft::WRL::ComPtr<ID3D12CommandAllocator>, kSwapBufferCount> cmdAllocators_{};
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmdList_;
    Microsoft::WRL::ComPtr<ID3D12Fence> internalFence_;
    HANDLE internalFenceEvent_ = nullptr;
    uint64_t internalFenceValue_ = 0;
    std::array<uint64_t, kSwapBufferCount> frameFenceValues_{};

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvUavHeap_;
    uint32_t srvUavDescriptorSize_ = 0;

    // Imported zero-copy textures + fence from 32-bit Gothic2.exe (D3D11)
    std::array<ImportedRingSlot, ipc::kRingBufferCount> importedSlots_{};
    Microsoft::WRL::ComPtr<ID3D12Fence> sharedFence_;
    uint32_t importedGeneration_ = 0;

    // Native D3D12 intermediate buffers (triple-buffered DLSS output prevents cross-frame GPU stalls)
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kSwapBufferCount> dlssOutputColor_{}; // R16G16B16A16_FLOAT
    Microsoft::WRL::ComPtr<ID3D12Resource> hudlessHdrTex_;     // SwapChain format   (outputW x outputH)
    Microsoft::WRL::ComPtr<ID3D12Resource> finalCompositeTex_; // SwapChain format   (outputW x outputH)

    // Lightweight GPU timestamp profiling (4 queries per backbuffer: Start, PostDLSS, PostHDR, End)
    static constexpr uint32_t kTimestampsPerFrame = 4;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> timestampHeap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> timestampReadback_;
    uint64_t gpuTimestampFreq_ = 0;
    std::array<bool, kSwapBufferCount> timestampSlotValid_{};
    float smoothedDlssGpuMs_  = 0.0f;
    float smoothedHdrGpuMs_   = 0.0f;
    float smoothedTotalGpuMs_ = 0.0f;
    float smoothedHostCpuMs_  = 0.0f;

    HWND gameHwnd_ = nullptr;
    HWND presentHwnd_ = nullptr;
    bool hasPresentedFrame_ = false;
    bool presentVisible_ = false;
    bool lastSyncedFocused_ = false;
    RECT lastSyncedRect_{};
    bool tearingSupported_ = false;
    bool monitorSupportsHdr_ = false;
    float displayMaxLuminanceNits_ = 1000.0f;

    uint32_t renderWidth_ = 0;
    uint32_t renderHeight_ = 0;
    uint32_t outputWidth_ = 0;
    uint32_t outputHeight_ = 0;
    ipc::HdrOutputMode activeHdrMode_ = ipc::HdrOutputMode::Off_SDR;
    DXGI_FORMAT swapFormat_ = DXGI_FORMAT_R8G8B8A8_UNORM;

    // FPS tracking
    std::chrono::steady_clock::time_point lastFpsTime_{};
    uint32_t framesSinceFpsSample_ = 0;
    float smoothedNativeFps_ = 0.0f;
};

} // namespace g2dlss::host64
