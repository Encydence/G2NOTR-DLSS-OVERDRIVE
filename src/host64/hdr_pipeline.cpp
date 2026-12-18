#include "host64/hdr_pipeline.h"
#include "shared/logger.h"

#include <d3dcompiler.h>
#include <cmath>
#include <cstring>

namespace g2dlss::host64 {

namespace {

// Embedded HLSL Compute Shader (mirrors shaders/CS_HDRMaster.hlsl)
// Performs peak-aware HDR tone mapping, Rec.709 -> Rec.2020 gamut mapping,
// SMPTE ST.2084 PQ encoding (HDR10) or scRGB FP16 80-nit encoding, and
// clean UI paper-white HDR compositing with HUD-less output for DLSS-FG.
constexpr const char* kHdrMasterHlsl = R"HLSL(
cbuffer HdrMasterCB : register(b0)
{
    uint  g_Width;
    uint  g_Height;
    uint  g_OutputMode;        // 0 = SDR, 1 = scRGB FP16, 2 = HDR10 PQ
    uint  g_ToneMapper;        // 0 = Passthrough, 1 = ACES HDR, 2 = Neutral HDR, 3 = Reinhard Peak

    float g_PeakNits;
    float g_MinNits;
    float g_PaperWhiteNits;
    float g_UiBrightnessNits;

    float g_ExposureScale;
    float g_Saturation;
    float g_Contrast;
    uint  g_HasUiOverlay;

    uint  g_InputIsLinearHdr;
    uint  g_EnableAutoHdrExpand;
    float g_Pad0;
    float g_Pad1;
};

Texture2D<float4>   g_SceneColor : register(t0);
Texture2D<float4>   g_UiOverlay  : register(t1);

RWTexture2D<float4> g_OutHudless : register(u0);
RWTexture2D<float4> g_OutFinal   : register(u1);

static const float3 kRec709Luma = float3(0.2126, 0.7152, 0.0722);

// Exact ITU-R BT.709 -> ITU-R BT.2020 linear primaries matrix (D65)
float3 Rec709ToRec2020(float3 c)
{
    static const float3x3 mat = float3x3(
        0.6274040, 0.3292820, 0.0433136,
        0.0690970, 0.9195400, 0.0113612,
        0.0163916, 0.0880132, 0.8955950
    );
    return mul(mat, c);
}

float3 SrgbToLinear(float3 c)
{
    c = max(c, 0.0);
    float3 lo = c / 12.92;
    float3 hi = pow((c + 0.055) / 1.055, 2.4);
    return (c <= 0.04045) ? lo : hi;
}

float3 LinearToSrgb(float3 c)
{
    c = saturate(c);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return (c <= 0.0031308) ? lo : hi;
}

// SMPTE ST.2084 Perceptual Quantizer (PQ) inverse EOTF: linear nits [0..10000] -> [0..1]
float3 LinearNitsToPQ(float3 nits)
{
    float3 L = saturate(nits / 10000.0);
    const float m1 = 2610.0 / 16384.0;
    const float m2 = (2523.0 / 4096.0) * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = (2413.0 / 4096.0) * 32.0;
    const float c3 = (2392.0 / 4096.0) * 32.0;

    float3 Lm1 = pow(L, m1);
    float3 num = c1 + c2 * Lm1;
    float3 den = 1.0 + c3 * Lm1;
    return pow(saturate(num / den), m2);
}

// Smooth inverse-Reinhard highlight expansion when source is SDR-clamped
float3 AutoHdrExpand(float3 linearRgb, float maxRatio)
{
    float lum = dot(linearRgb, kRec709Luma);
    if (lum <= 0.65)
    {
        return linearRgb;
    }
    float t = saturate((lum - 0.65) / 0.35);
    float boost = 1.0 + (maxRatio - 1.0) * (t * t * t) * 0.45;
    return linearRgb * boost;
}

// Peak-aware HDR ACES Filmic curve (maps linear scene light -> display nits)
float3 ToneMapAcesHDR(float3 x, float paperWhiteNits, float peakNits)
{
    // Scale scene 1.0 to paper white ratio while preserving extended specular headroom
    float maxRatio = max(peakNits / max(paperWhiteNits, 80.0), 1.0);
    float3 c = x;

    // Soft shoulder roll-off into [0, maxRatio] with ACES-inspired contrast toe
    float lum = max(dot(c, kRec709Luma), 1e-6);
    float a = 2.51;
    float b = 0.03;
    float k = 2.43;
    float d = 0.59;
    float e = 0.14;

    // Blend filmic midtone curve with extended peak luminance shoulder
    float filmicLum = (lum * (a * lum + b)) / (lum * (k * lum + d) + e);
    float hdrShoulder = (lum * (1.0 + lum / (maxRatio * maxRatio))) / (1.0 + lum / maxRatio);
    float blend = saturate((lum - 0.5) / 1.5);
    float targetLum = lerp(filmicLum, min(hdrShoulder, maxRatio), blend);

    float3 mapped = c * (targetLum / lum);
    return min(mapped, maxRatio) * paperWhiteNits;
}

// Hue-preserving Neutral HDR highlight roll-off (ideal for Gothic 2 torches, magic, sky)
float3 ToneMapNeutralHDR(float3 x, float paperWhiteNits, float peakNits)
{
    float maxRatio = max(peakNits / max(paperWhiteNits, 80.0), 1.0);
    float startCompression = 0.80 * maxRatio;
    float peak = max(x.r, max(x.g, x.b));
    if (peak <= startCompression)
    {
        return x * paperWhiteNits;
    }
    float d = maxRatio - startCompression;
    float newPeak = maxRatio - (d * d) / (peak + d - startCompression);
    float3 compressed = x * (newPeak / max(peak, 1e-6));

    // Gentle highlight desaturation toward white at extreme peaks
    float g = 1.0 - 1.0 / (0.15 * (peak - newPeak) + 1.0);
    float3 outLinear = lerp(compressed, float3(newPeak, newPeak, newPeak), g * 0.35);
    return outLinear * paperWhiteNits;
}

// Extended Luminance Reinhard roll-off calibrated to display peak nits
float3 ToneMapReinhardPeak(float3 x, float paperWhiteNits, float peakNits)
{
    float maxRatio = max(peakNits / max(paperWhiteNits, 80.0), 1.0);
    float lum = max(dot(x, kRec709Luma), 1e-6);
    float newLum = (lum * (1.0 + lum / (maxRatio * maxRatio))) / (1.0 + lum);
    return min(x * (newLum / lum), maxRatio) * paperWhiteNits;
}

// Encode linear Rec.709 nits into active SwapChain format
float3 EncodeDisplayOutput(float3 linearRec709Nits)
{
    linearRec709Nits = max(linearRec709Nits, g_MinNits);

    if (g_OutputMode == 1)
    {
        // scRGB FP16: Linear Rec.709 where 1.0 == 80 nits (Windows DWM standard)
        return linearRec709Nits / 80.0;
    }
    else if (g_OutputMode == 2)
    {
        // HDR10 PQ: Rec.2020 + SMPTE ST.2084 PQ
        float3 rec2020Nits = max(Rec709ToRec2020(linearRec709Nits), 0.0);
        return LinearNitsToPQ(rec2020Nits);
    }
    else
    {
        // SDR Fallback: normalize by paper white and encode sRGB G2.2
        float3 sdrLinear = saturate(linearRec709Nits / max(g_PaperWhiteNits, 80.0));
        return LinearToSrgb(sdrLinear);
    }
}

[numthreads(8, 8, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= g_Width || dtid.y >= g_Height)
    {
        return;
    }

    int3 coord = int3(dtid.xy, 0);
    uint srcW = g_Width;
    uint srcH = g_Height;
    g_SceneColor.GetDimensions(srcW, srcH);

    int3 sceneCoord = coord;
    if (srcW != g_Width || srcH != g_Height)
    {
        uint2 mapped = uint2(
            (dtid.x * srcW) / max(g_Width, 1u),
            (dtid.y * srcH) / max(g_Height, 1u));
        sceneCoord = int3(min(mapped, uint2(srcW - 1, srcH - 1)), 0);
    }

    float3 scene = max(g_SceneColor.Load(sceneCoord).rgb, 0.0);

    // Optional Auto-HDR highlight expansion if GD3D11 provided SDR-clamped input
    float maxRatio = max(g_PeakNits / max(g_PaperWhiteNits, 80.0), 1.0);
    if (g_InputIsLinearHdr == 0 && g_EnableAutoHdrExpand != 0 && g_OutputMode != 0)
    {
        scene = AutoHdrExpand(scene, maxRatio);
    }

    // Apply Exposure, Contrast (around 18% mid-grey), and Luminance-Preserving Saturation
    scene *= g_ExposureScale;
    scene = max(0.18 * pow(max(scene / 0.18, 1e-6), g_Contrast), 0.0);
    float luma = dot(scene, kRec709Luma);
    scene = max(lerp(float3(luma, luma, luma), scene, g_Saturation), 0.0);

    // Map linear scene light -> linear Rec.709 nits
    float3 sceneNits;
    if (g_ToneMapper == 0)
    {
        sceneNits = min(scene * g_PaperWhiteNits, g_PeakNits);
    }
    else if (g_ToneMapper == 1)
    {
        sceneNits = ToneMapAcesHDR(scene, g_PaperWhiteNits, g_PeakNits);
    }
    else if (g_ToneMapper == 2)
    {
        sceneNits = ToneMapNeutralHDR(scene, g_PaperWhiteNits, g_PeakNits);
    }
    else
    {
        sceneNits = ToneMapReinhardPeak(scene, g_PaperWhiteNits, g_PeakNits);
    }

    // Write HUD-less mastered output for DLSS Frame Generation
    float3 hudlessEncoded = EncodeDisplayOutput(sceneNits);
    g_OutHudless[dtid.xy] = float4(hudlessEncoded, 1.0);

    // Composite Gothic 2 2D UI / HUD cleanly in linear nits space at calibrated UI brightness
    float3 finalNits = sceneNits;
    if (g_HasUiOverlay != 0)
    {
        float4 uiSrgb = g_UiOverlay.Load(coord);
        if (uiSrgb.a > 1e-4)
        {
            float3 uiLinearNits = SrgbToLinear(uiSrgb.rgb) * g_UiBrightnessNits;
            finalNits = lerp(sceneNits, uiLinearNits, saturate(uiSrgb.a));
        }
    }

    float3 finalEncoded = EncodeDisplayOutput(finalNits);
    g_OutFinal[dtid.xy] = float4(finalEncoded, 1.0);
}
)HLSL";

} // namespace

bool HdrPipeline::Initialize(ID3D12Device* device) {
    if (!device) {
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> csBlob;
    Microsoft::WRL::ComPtr<ID3DBlob> errBlob;
    HRESULT hr = D3DCompile(
        kHdrMasterHlsl,
        std::strlen(kHdrMasterHlsl),
        "CS_HDRMaster.hlsl",
        nullptr,
        nullptr,
        "CSMain",
        "cs_5_1",
        D3DCOMPILE_OPTIMIZATION_LEVEL3,
        0,
        &csBlob,
        &errBlob);
    if (FAILED(hr)) {
        G2_LOG_ERROR("Failed to compile CS_HDRMaster.hlsl: hr=0x%08X %s",
            static_cast<unsigned>(hr),
            errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "");
        return false;
    }

    // Root Signature:
    //   [0] Root Constants (16 DWORDs -> b0)
    //   [1] Descriptor Table: 2 SRVs (t0 = SceneColor, t1 = UIOverlay)
    //   [2] Descriptor Table: 2 UAVs (u0 = HudlessOut, u1 = FinalOut)
    D3D12_DESCRIPTOR_RANGE srvRange{};
    srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors = 2;
    srvRange.BaseShaderRegister = 0;

    D3D12_DESCRIPTOR_RANGE uavRange{};
    uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    uavRange.NumDescriptors = 2;
    uavRange.BaseShaderRegister = 0;

    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.Num32BitValues = sizeof(HdrConstants) / 4;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &srvRange;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[2].DescriptorTable.NumDescriptorRanges = 1;
    params[2].DescriptorTable.pDescriptorRanges = &uavRange;
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = 3;
    rsDesc.pParameters = params;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    Microsoft::WRL::ComPtr<ID3DBlob> sigBlob;
    hr = D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob);
    if (FAILED(hr)) {
        G2_LOG_ERROR("D3D12SerializeRootSignature failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    hr = device->CreateRootSignature(
        0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(), IID_PPV_ARGS(&rootSignature_));
    if (FAILED(hr)) {
        G2_LOG_ERROR("CreateRootSignature failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = rootSignature_.Get();
    psoDesc.CS.pShaderBytecode = csBlob->GetBufferPointer();
    psoDesc.CS.BytecodeLength = csBlob->GetBufferSize();

    hr = device->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&pipelineState_));
    if (FAILED(hr)) {
        G2_LOG_ERROR("CreateComputePipelineState (HdrPipeline) failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    G2_LOG_INFO("Native HDR Mastering Compute Pipeline initialized (scRGB FP16 + HDR10 PQ + SDR)");
    return true;
}

void HdrPipeline::Shutdown() {
    pipelineState_.Reset();
    rootSignature_.Reset();
}

void HdrPipeline::Dispatch(
    ID3D12GraphicsCommandList* cmdList,
    ID3D12DescriptorHeap* srvUavHeap,
    D3D12_GPU_DESCRIPTOR_HANDLE srvTableBase,
    D3D12_GPU_DESCRIPTOR_HANDLE uavTableBase,
    uint32_t outputWidth,
    uint32_t outputHeight,
    const ipc::HdrConfigBlock& hdrCfg,
    ipc::HdrOutputMode activeOutputMode,
    bool hasUiOverlay) {
    if (!cmdList || !rootSignature_ || !pipelineState_ || !srvUavHeap) {
        return;
    }

    HdrConstants cb{};
    cb.width = outputWidth;
    cb.height = outputHeight;
    cb.outputMode = static_cast<uint32_t>(activeOutputMode);
    cb.toneMapper = hdrCfg.toneMapper;
    cb.peakLuminanceNits = hdrCfg.peakLuminanceNits;
    cb.minLuminanceNits = hdrCfg.minLuminanceNits;
    cb.paperWhiteNits = hdrCfg.paperWhiteNits;
    cb.uiBrightnessNits = hdrCfg.uiBrightnessNits;
    cb.exposureScale = std::pow(2.0f, hdrCfg.exposureBiasEV);
    cb.saturation = hdrCfg.saturation;
    cb.contrast = hdrCfg.contrast;
    cb.hasUiOverlay = hasUiOverlay ? 1u : 0u;
    cb.inputIsLinearHdr = hdrCfg.inputIsLinearHDR;
    cb.enableAutoHdrExpand = hdrCfg.enableAutoHdrExpand;

    ID3D12DescriptorHeap* heaps[1] = { srvUavHeap };
    cmdList->SetDescriptorHeaps(1, heaps);
    cmdList->SetComputeRootSignature(rootSignature_.Get());
    cmdList->SetPipelineState(pipelineState_.Get());
    cmdList->SetComputeRoot32BitConstants(0, sizeof(HdrConstants) / 4, &cb, 0);
    cmdList->SetComputeRootDescriptorTable(1, srvTableBase);
    cmdList->SetComputeRootDescriptorTable(2, uavTableBase);

    const uint32_t groupsX = (outputWidth + 7u) / 8u;
    const uint32_t groupsY = (outputHeight + 7u) / 8u;
    cmdList->Dispatch(groupsX, groupsY, 1);
}

} // namespace g2dlss::host64
