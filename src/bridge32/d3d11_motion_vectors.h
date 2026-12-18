#pragma once

#include "shared/ipc_protocol.h"

#include <d3d11_4.h>
#include <wrl/client.h>
#include <cstdint>

namespace g2dlss::bridge32 {

// Computes normalized UV motion vectors + resolves depth buffer + converts color if needed
// directly on the 32-bit D3D11 GPU before handing off via NT Shared Handles.
class D3D11MotionVectorPass {
public:
    bool Initialize(ID3D11Device* device);
    void Shutdown();

    bool Execute(
        ID3D11Device* device,
        ID3D11DeviceContext* context,
        ID3D11Texture2D* srcColor,
        ID3D11Texture2D* srcDepth,
        ID3D11Texture2D* srcOptionalObjVelocity,
        ID3D11Texture2D* dstSharedColor,
        ID3D11Texture2D* dstSharedDepth,
        ID3D11Texture2D* dstSharedMVec,
        const ipc::Float4x4& clipToPrevClip,
        uint32_t renderWidth,
        uint32_t renderHeight,
        bool depthInverted,
        bool inputIsLinearHdr);

private:
    bool CreateOrUpdateViews(
        ID3D11Device* device,
        ID3D11Texture2D* srcDepth,
        ID3D11Texture2D* srcColor,
        ID3D11Texture2D* srcObjVel,
        ID3D11Texture2D* dstColor,
        ID3D11Texture2D* dstDepth,
        ID3D11Texture2D* dstMVec,
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outDepthSrv,
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outColorSrv,
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outObjVelSrv,
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>& outColorUav,
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>& outDepthUav,
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>& outMVecUav);

    struct alignas(16) MotionVectorCB {
        float clipToPrevClip[16];
        uint32_t width;
        uint32_t height;
        uint32_t hasObjVelocity;
        uint32_t depthInverted;
        uint32_t inputIsLinearHdr;
        uint32_t copyColorInShader;
        float pad0;
        float pad1;
    };

    Microsoft::WRL::ComPtr<ID3D11ComputeShader> computeShader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constantBuffer_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingColorTex_;
    uint32_t stagingW_ = 0;
    uint32_t stagingH_ = 0;
    DXGI_FORMAT stagingFmt_ = DXGI_FORMAT_UNKNOWN;
    bool initialized_ = false;
};

} // namespace g2dlss::bridge32
