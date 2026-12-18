#pragma once

#include "shared/ipc_protocol.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>

namespace g2dlss::host64 {

// Native D3D12 HDR Mastering & UI Compositing Compute Pipeline:
//   - Input:  Upscaled Linear FP16 Scene Color + Optional Native-Res RGBA8 Gothic 2 UI
//   - Output: Dual HDR outputs matching active SwapChain color space:
//       u0 = HUD-less HDR texture (fed to DLSS Frame Generation -> zero UI ghosting!)
//       u1 = Final Composited HDR texture (HDR world + calibrated paper-white UI -> Backbuffer)
class HdrPipeline {
public:
    bool Initialize(ID3D12Device* device);
    void Shutdown();

    void Dispatch(
        ID3D12GraphicsCommandList* cmdList,
        ID3D12DescriptorHeap* srvUavHeap,
        D3D12_GPU_DESCRIPTOR_HANDLE srvTableBase, // t0 = SceneColor, t1 = UIOverlay
        D3D12_GPU_DESCRIPTOR_HANDLE uavTableBase, // u0 = HudlessOut, u1 = FinalCompositeOut
        uint32_t outputWidth,
        uint32_t outputHeight,
        const ipc::HdrConfigBlock& hdrCfg,
        ipc::HdrOutputMode activeOutputMode,
        bool hasUiOverlay);

private:
    struct alignas(16) HdrConstants {
        uint32_t width;
        uint32_t height;
        uint32_t outputMode;       // 0 = SDR, 1 = scRGB FP16, 2 = HDR10 PQ
        uint32_t toneMapper;       // 0 = Passthrough, 1 = ACES HDR, 2 = Neutral HDR, 3 = Reinhard Peak

        float peakLuminanceNits;
        float minLuminanceNits;
        float paperWhiteNits;
        float uiBrightnessNits;

        float exposureScale;
        float saturation;
        float contrast;
        uint32_t hasUiOverlay;

        uint32_t inputIsLinearHdr;
        uint32_t enableAutoHdrExpand;
        float pad0;
        float pad1;
    };

    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState_;
};

} // namespace g2dlss::host64
