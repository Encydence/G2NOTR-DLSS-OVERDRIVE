#include "bridge32/d3d11_motion_vectors.h"
#include "shared/logger.h"

#include <d3dcompiler.h>
#include <cstring>

namespace g2dlss::bridge32 {

namespace {

// Embedded HLSL Compute Shader (mirrors shaders/CS_MotionVectors.hlsl)
// Resolves D3D11 depth (D32 / D24S8 / R32F) into shared R32_FLOAT,
// computes camera depth-reprojection motion vectors (merged with optional
// per-object skeletal/VOB velocity), and optionally converts scene color into FP16.
constexpr const char* kMotionVectorShaderHlsl = R"HLSL(
cbuffer MotionVectorParams : register(b0)
{
    row_major float4x4 g_ClipToPrevClip;
    uint g_Width;
    uint g_Height;
    uint g_HasObjVelocity;
    uint g_DepthInverted;
    uint g_InputIsLinearHdr;
    uint g_CopyColorInShader;
    float g_Pad0;
    float g_Pad1;
};

Texture2D<float>  g_SrcDepth  : register(t0);
Texture2D<float4> g_SrcColor  : register(t1);
Texture2D<float2> g_SrcObjVel : register(t2);

RWTexture2D<float>  g_DstDepth : register(u0);
RWTexture2D<float2> g_DstMVec  : register(u1);
RWTexture2D<float4> g_DstColor : register(u2);

float3 SrgbToLinear(float3 c)
{
    float3 lo = c / 12.92;
    float3 hi = pow(max(c + 0.055, 0.0) / 1.055, 2.4);
    return (c <= 0.04045) ? lo : hi;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= g_Width || dtid.y >= g_Height)
    {
        return;
    }

    int3 coord = int3(dtid.xy, 0);
    uint depthW = g_Width;
    uint depthH = g_Height;
    g_SrcDepth.GetDimensions(depthW, depthH);
    int3 depthCoord = coord;
    if (depthW != g_Width || depthH != g_Height)
    {
        uint2 mapped = uint2(
            (dtid.x * depthW) / max(g_Width, 1u),
            (dtid.y * depthH) / max(g_Height, 1u));
        depthCoord = int3(min(mapped, uint2(max(depthW, 1u) - 1u, max(depthH, 1u) - 1u)), 0);
    }
    float depth = g_SrcDepth.Load(depthCoord);
    g_DstDepth[dtid.xy] = depth;

    // Copy / convert scene color if source format differs from R16G16B16A16_FLOAT
    if (g_CopyColorInShader != 0)
    {
        float4 col = g_SrcColor.Load(coord);
        if (g_InputIsLinearHdr == 0)
        {
            col.rgb = SrgbToLinear(max(col.rgb, 0.0));
        }
        g_DstColor[dtid.xy] = col;
    }

    // Current pixel center in UV [0,1] and NDC [-1,1] (Y-up in clip space)
    float2 uv = (float2(dtid.xy) + 0.5) / float2(g_Width, g_Height);
    float2 ndcCur = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);

    float2 mvUV = float2(0.0, 0.0);

    // If GD3D11 supplied per-object skeletal/VOB motion vectors, prefer them for moving objects
    bool usedObjVel = false;
    if (g_HasObjVelocity != 0)
    {
        float2 objVel = g_SrcObjVel.Load(coord);
        if (abs(objVel.x) + abs(objVel.y) > 1e-6)
        {
            mvUV = objVel;
            usedObjVel = true;
        }
    }

    if (!usedObjVel)
    {
        // Reproject current clip position -> previous frame clip position
        float4 curClip = float4(ndcCur, depth, 1.0);
        float4 prevClip = mul(curClip, g_ClipToPrevClip);

        if (abs(prevClip.w) > 1e-6)
        {
            float2 prevNdc = prevClip.xy / prevClip.w;
            float2 prevUV = float2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5);
            // Streamline convention: motion vector points from current pixel -> previous pixel (prevUV - curUV)
            mvUV = prevUV - uv;
        }
    }

    // Clamp extreme reprojection spikes (e.g. near-plane / sky discontinuities)
    mvUV = clamp(mvUV, float2(-2.0, -2.0), float2(2.0, 2.0));
    g_DstMVec[dtid.xy] = mvUV;
}
)HLSL";

DXGI_FORMAT ResolveDepthSrvFormat(DXGI_FORMAT texFormat) {
    switch (texFormat) {
        case DXGI_FORMAT_R32_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT:
        case DXGI_FORMAT_R32_FLOAT:
            return DXGI_FORMAT_R32_FLOAT;
        case DXGI_FORMAT_R24G8_TYPELESS:
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
        case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
            return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        case DXGI_FORMAT_R32G8X24_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
            return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        case DXGI_FORMAT_R16_TYPELESS:
        case DXGI_FORMAT_D16_UNORM:
        case DXGI_FORMAT_R16_UNORM:
            return DXGI_FORMAT_R16_UNORM;
        default:
            return DXGI_FORMAT_R32_FLOAT;
    }
}

DXGI_FORMAT ResolveColorSrvFormat(DXGI_FORMAT texFormat) {
    switch (texFormat) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:      return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:      return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:  return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:   return DXGI_FORMAT_R10G10B10A2_UNORM;
        default:                                 return texFormat;
    }
}

} // namespace

bool D3D11MotionVectorPass::Initialize(ID3D11Device* device) {
    if (!device) {
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> csBlob;
    Microsoft::WRL::ComPtr<ID3DBlob> errBlob;
    HRESULT hr = D3DCompile(
        kMotionVectorShaderHlsl,
        std::strlen(kMotionVectorShaderHlsl),
        "CS_MotionVectors.hlsl",
        nullptr,
        nullptr,
        "CSMain",
        "cs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3,
        0,
        &csBlob,
        &errBlob);
    if (FAILED(hr)) {
        G2_LOG_ERROR("Failed to compile CS_MotionVectors.hlsl: hr=0x%08X %s",
            static_cast<unsigned>(hr),
            errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "");
        return false;
    }

    hr = device->CreateComputeShader(
        csBlob->GetBufferPointer(),
        csBlob->GetBufferSize(),
        nullptr,
        &computeShader_);
    if (FAILED(hr)) {
        G2_LOG_ERROR("CreateComputeShader failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = sizeof(MotionVectorCB);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    hr = device->CreateBuffer(&cbDesc, nullptr, &constantBuffer_);
    if (FAILED(hr)) {
        G2_LOG_ERROR("CreateBuffer (MotionVectorCB) failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    initialized_ = true;
    G2_LOG_INFO("D3D11MotionVectorPass initialized (CS 5.0)");
    return true;
}

void D3D11MotionVectorPass::Shutdown() {
    stagingColorTex_.Reset();
    stagingW_ = 0;
    stagingH_ = 0;
    stagingFmt_ = DXGI_FORMAT_UNKNOWN;
    constantBuffer_.Reset();
    computeShader_.Reset();
    initialized_ = false;
}

bool D3D11MotionVectorPass::CreateOrUpdateViews(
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
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>& outMVecUav) {
    D3D11_TEXTURE2D_DESC depthDesc{};
    srcDepth->GetDesc(&depthDesc);

    D3D11_SHADER_RESOURCE_VIEW_DESC depthSrvDesc{};
    depthSrvDesc.Format = ResolveDepthSrvFormat(depthDesc.Format);
    depthSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    depthSrvDesc.Texture2D.MipLevels = 1;
    if (FAILED(device->CreateShaderResourceView(srcDepth, &depthSrvDesc, &outDepthSrv))) {
        return false;
    }

    if (srcColor) {
        D3D11_TEXTURE2D_DESC colDesc{};
        srcColor->GetDesc(&colDesc);
        if (colDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE) {
            D3D11_SHADER_RESOURCE_VIEW_DESC colSrvDesc{};
            colSrvDesc.Format = ResolveColorSrvFormat(colDesc.Format);
            colSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            colSrvDesc.Texture2D.MipLevels = 1;
            device->CreateShaderResourceView(srcColor, &colSrvDesc, &outColorSrv);
        }
    }

    if (srcObjVel) {
        D3D11_SHADER_RESOURCE_VIEW_DESC velSrvDesc{};
        velSrvDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
        velSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        velSrvDesc.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(srcObjVel, &velSrvDesc, &outObjVelSrv);
    }

    D3D11_UNORDERED_ACCESS_VIEW_DESC depthUavDesc{};
    depthUavDesc.Format = DXGI_FORMAT_R32_FLOAT;
    depthUavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    if (FAILED(device->CreateUnorderedAccessView(dstDepth, &depthUavDesc, &outDepthUav))) {
        return false;
    }

    D3D11_UNORDERED_ACCESS_VIEW_DESC mvecUavDesc{};
    mvecUavDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
    mvecUavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    if (FAILED(device->CreateUnorderedAccessView(dstMVec, &mvecUavDesc, &outMVecUav))) {
        return false;
    }

    D3D11_UNORDERED_ACCESS_VIEW_DESC colorUavDesc{};
    colorUavDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    colorUavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    if (FAILED(device->CreateUnorderedAccessView(dstColor, &colorUavDesc, &outColorUav))) {
        return false;
    }

    return true;
}

bool D3D11MotionVectorPass::Execute(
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
    bool inputIsLinearHdr) {
    if (!initialized_ || !device || !context || !srcColor || !srcDepth || !dstSharedColor || !dstSharedDepth || !dstSharedMVec) {
        return false;
    }

    D3D11_TEXTURE2D_DESC srcColDesc{};
    srcColor->GetDesc(&srcColDesc);
    D3D11_TEXTURE2D_DESC dstColDesc{};
    dstSharedColor->GetDesc(&dstColDesc);

    const bool fastColorCopy =
        (srcColDesc.Format == dstColDesc.Format) &&
        (srcColDesc.Width == dstColDesc.Width) &&
        (srcColDesc.Height == dstColDesc.Height) &&
        inputIsLinearHdr;

    if (fastColorCopy) {
        context->CopyResource(dstSharedColor, srcColor);
    }

    // If srcColor cannot be bound as SRV (e.g. DXGI SwapChain backbuffer), copy into a GPU SRV staging texture
    ID3D11Texture2D* colorForSrv = srcColor;
    if (!fastColorCopy && !(srcColDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) {
        if (!stagingColorTex_ || stagingW_ != srcColDesc.Width || stagingH_ != srcColDesc.Height || stagingFmt_ != srcColDesc.Format) {
            stagingColorTex_.Reset();
            D3D11_TEXTURE2D_DESC stDesc{};
            stDesc.Width = srcColDesc.Width;
            stDesc.Height = srcColDesc.Height;
            stDesc.MipLevels = 1;
            stDesc.ArraySize = 1;
            stDesc.Format = srcColDesc.Format;
            stDesc.SampleDesc.Count = 1;
            stDesc.Usage = D3D11_USAGE_DEFAULT;
            stDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(device->CreateTexture2D(&stDesc, nullptr, &stagingColorTex_))) {
                stagingW_ = stDesc.Width;
                stagingH_ = stDesc.Height;
                stagingFmt_ = stDesc.Format;
            }
        }
        if (stagingColorTex_) {
            context->CopyResource(stagingColorTex_.Get(), srcColor);
            colorForSrv = stagingColorTex_.Get();
        }
    }

    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> depthSrv;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> colorSrv;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> objVelSrv;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> colorUav;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> depthUav;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> mvecUav;

    if (!CreateOrUpdateViews(
            device, srcDepth, colorForSrv, srcOptionalObjVelocity,
            dstSharedColor, dstSharedDepth, dstSharedMVec,
            depthSrv, colorSrv, objVelSrv, colorUav, depthUav, mvecUav)) {
        return false;
    }

    // Update constant buffer
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(constantBuffer_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        auto* cb = static_cast<MotionVectorCB*>(mapped.pData);
        std::memcpy(cb->clipToPrevClip, clipToPrevClip.m, sizeof(cb->clipToPrevClip));
        cb->width = renderWidth;
        cb->height = renderHeight;
        cb->hasObjVelocity = (objVelSrv != nullptr) ? 1u : 0u;
        cb->depthInverted = depthInverted ? 1u : 0u;
        cb->inputIsLinearHdr = inputIsLinearHdr ? 1u : 0u;
        cb->copyColorInShader = (!fastColorCopy && colorSrv != nullptr) ? 1u : 0u;
        cb->pad0 = 0.0f;
        cb->pad1 = 0.0f;
        context->Unmap(constantBuffer_.Get(), 0);
    }

    // Save current CS state so we never disturb GD3D11's pipeline state
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> prevCS;
    ID3D11ShaderResourceView* prevSrvs[3]{};
    ID3D11UnorderedAccessView* prevUavs[3]{};
    ID3D11Buffer* prevCb = nullptr;

    context->CSGetShader(&prevCS, nullptr, nullptr);
    context->CSGetShaderResources(0, 3, prevSrvs);
    context->CSGetUnorderedAccessViews(0, 3, prevUavs);
    context->CSGetConstantBuffers(0, 1, &prevCb);

    // Unbind depth/color from OM if currently bound as DSV/RTV to avoid D3D11 hazard
    ID3D11RenderTargetView* savedRtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ID3D11DepthStencilView* savedDsv = nullptr;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRtvs, &savedDsv);
    ID3D11RenderTargetView* nullRtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, nullRtvs, nullptr);

    ID3D11ShaderResourceView* srvs[3] = { depthSrv.Get(), colorSrv.Get(), objVelSrv.Get() };
    ID3D11UnorderedAccessView* uavs[3] = { depthUav.Get(), mvecUav.Get(), colorUav.Get() };
    ID3D11Buffer* cb = constantBuffer_.Get();

    context->CSSetShader(computeShader_.Get(), nullptr, 0);
    context->CSSetConstantBuffers(0, 1, &cb);
    context->CSSetShaderResources(0, 3, srvs);
    context->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);

    const uint32_t groupsX = (renderWidth + 7u) / 8u;
    const uint32_t groupsY = (renderHeight + 7u) / 8u;
    context->Dispatch(groupsX, groupsY, 1);

    // Unbind our UAVs/SRVs and restore GD3D11 state cleanly
    ID3D11ShaderResourceView* nullSrvs[3]{};
    ID3D11UnorderedAccessView* nullUavs[3]{};
    context->CSSetShaderResources(0, 3, nullSrvs);
    context->CSSetUnorderedAccessViews(0, 3, nullUavs, nullptr);

    context->CSSetShader(prevCS.Get(), nullptr, 0);
    context->CSSetConstantBuffers(0, 1, &prevCb);
    context->CSSetShaderResources(0, 3, prevSrvs);
    context->CSSetUnorderedAccessViews(0, 3, prevUavs, nullptr);
    context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRtvs, savedDsv);

    for (auto* p : prevSrvs) if (p) p->Release();
    for (auto* p : prevUavs) if (p) p->Release();
    if (prevCb) prevCb->Release();
    for (auto* p : savedRtvs) if (p) p->Release();
    if (savedDsv) savedDsv->Release();

    return true;
}

} // namespace g2dlss::bridge32
