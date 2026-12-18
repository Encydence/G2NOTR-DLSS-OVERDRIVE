#pragma once

#include "shared/ipc_protocol.h"

#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <string>

namespace g2dlss::bridge32 {

struct SharedRingSlot {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> colorTex; // R16G16B16A16_FLOAT (renderW x renderH)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depthTex; // R32_FLOAT          (renderW x renderH)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> mvecTex;  // R16G16_FLOAT       (renderW x renderH)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> uiTex;    // R8G8B8A8_UNORM     (outputW x outputH)

    HANDLE colorHandle = nullptr;
    HANDLE depthHandle = nullptr;
    HANDLE mvecHandle  = nullptr;
    HANDLE uiHandle    = nullptr;
};

// Manages WDDM 2.0+ named NT Shared Handles (textures + ID3D11Fence) so the 64-bit
// D3D12 Streamline host opens them zero-copy across the 32-bit -> 64-bit process boundary.
class D3D11SharedRing {
public:
    ~D3D11SharedRing();

    bool Initialize(
        ID3D11Device* device,
        ID3D11DeviceContext* context,
        const std::wstring& sessionPrefix,
        uint32_t renderWidth,
        uint32_t renderHeight,
        uint32_t outputWidth,
        uint32_t outputHeight);

    void Shutdown();

    bool EnsureDimensions(
        ID3D11Device* device,
        ID3D11DeviceContext* context,
        const std::wstring& sessionPrefix,
        uint32_t renderWidth,
        uint32_t renderHeight,
        uint32_t outputWidth,
        uint32_t outputHeight);

    SharedRingSlot& GetSlot(uint32_t index) { return slots_[index % ipc::kRingBufferCount]; }
    uint64_t SignalGpuFence(ID3D11DeviceContext* context);
    uint32_t GetGenerationId() const { return generationId_; }
    uint32_t GetRenderWidth() const { return renderWidth_; }
    uint32_t GetRenderHeight() const { return renderHeight_; }
    uint32_t GetOutputWidth() const { return outputWidth_; }
    uint32_t GetOutputHeight() const { return outputHeight_; }
    LUID GetAdapterLuid() const { return adapterLuid_; }

private:
    bool CreateSharedTexture(
        ID3D11Device* device,
        uint32_t width,
        uint32_t height,
        DXGI_FORMAT format,
        UINT bindFlags,
        const std::wstring& handleName,
        Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTex,
        HANDLE& outHandle);

    std::array<SharedRingSlot, ipc::kRingBufferCount> slots_{};
    Microsoft::WRL::ComPtr<ID3D11Fence> sharedFence_;
    HANDLE fenceHandle_ = nullptr;
    uint64_t fenceValue_ = 0;

    uint32_t generationId_ = 0;
    uint32_t renderWidth_ = 0;
    uint32_t renderHeight_ = 0;
    uint32_t outputWidth_ = 0;
    uint32_t outputHeight_ = 0;
    LUID adapterLuid_{};
};

} // namespace g2dlss::bridge32
