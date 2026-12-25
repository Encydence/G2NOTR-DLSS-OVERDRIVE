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
    uint  g_ToneMapper;        // 0 = ACES HDR, 1 = Neutral HDR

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

// ACES RRT/ODT Rec.709 D65 <-> AP1 working space matrices
static const float3x3 kAcesInputMat = float3x3(
    0.59719, 0.35458, 0.04823,
    0.07600, 0.90834, 0.01566,
    0.02840, 0.13383, 0.83777
);
static const float3x3 kAcesOutputMat = float3x3(
     1.60475, -0.53108, -0.07367,
    -0.10208,  1.10813, -0.00605,
    -0.00327, -0.07276,  1.07602
);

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

// Smooth BT.2446-inspired HDR Highlight Expansion for post-tonemap GD3D11 linear input.
// Keeps shadows and diffuse midtones anchored at PaperWhiteNits while lifting sunlit
// highlights, sky, waterfall foam, torches, and magic smoothly toward PeakNits.
float3 ExpandToHdrRange(float3 linearRgb, float maxRatio)
{
    float lum = dot(linearRgb, kRec709Luma);
    float maxC = max(linearRgb.r, max(linearRgb.g, linearRgb.b));
    float sig = lerp(lum, maxC, 0.45);
    if (sig <= 0.22 || maxRatio <= 1.05)
    {
        return linearRgb;
    }

    float u = saturate((sig - 0.22) / 0.78);
    // Target slightly above maxRatio at u=1 so the smooth HDR shoulder glides into full PeakNits
    float peakHeadroom = maxRatio * 1.35;
    float gain = 1.0 + (peakHeadroom - 1.0) * pow(u, 2.2);
    return linearRgb * gain;
}

// C1-continuous asymptotic HDR shoulder into [0, maxRatio] (no compression below startKnee)
float3 ApplySmoothHdrShoulder(float3 v, float maxRatio, float startKneeRatio)
{
    float startKnee = startKneeRatio * maxRatio;
    float d = max(maxRatio - startKnee, 1e-4);
    float3 rolled = maxRatio - (d * d) / max(v + d - startKnee, d);
    return (v <= startKnee) ? v : rolled;
}

// Mode 0: ACES HDR (AP1 filmic color space + subtle shadow richness + smooth peak-aware shoulder)
// Anchors diffuse white cleanly at paperWhiteNits (never double-crushed!) and rolls speculars to peakNits.
float3 ToneMapAcesHDR(float3 x, float paperWhiteNits, float peakNits)
{
    float maxRatio = max(peakNits / max(paperWhiteNits, 80.0), 1.0);

    // Transform Rec.709 -> ACES AP1 for authentic filmic highlight desaturation on fire/sky/sun
    float3 ap1 = max(mul(kAcesInputMat, x), 0.0);

    // Subtle filmic S-curve toe around 18% grey (deepens Gothic shadows without darkening midtones)
    ap1 = 0.18 * pow(max(ap1 / 0.18, 1e-6), 1.06);

    // Per-channel smooth HDR shoulder in AP1 -> naturally desaturates extreme peaks toward warm white
    ap1 = ApplySmoothHdrShoulder(ap1, maxRatio, 0.68);

    float3 outRec709 = max(mul(kAcesOutputMat, ap1), 0.0);
    return min(outRec709, maxRatio) * paperWhiteNits;
}

// Mode 1: Neutral HDR (Khronos / BT.2446 hue-preserving neutral highlight roll-off)
// Preserves original Gothic 2 shadows, midtones, and colors 1:1 while rolling peaks cleanly into peakNits.
float3 ToneMapNeutralHDR(float3 x, float paperWhiteNits, float peakNits)
{
    float maxRatio = max(peakNits / max(paperWhiteNits, 80.0), 1.0);
    float startCompression = 0.72 * maxRatio;
    float peak = max(x.r, max(x.g, x.b));
    if (peak <= startCompression)
    {
        return x * paperWhiteNits;
    }
    float d = max(maxRatio - startCompression, 1e-4);
    float newPeak = maxRatio - (d * d) / (peak + d - startCompression);
    float3 compressed = x * (newPeak / max(peak, 1e-6));

    // Very gentle highlight desaturation only at extreme speculars
    float g = 1.0 - 1.0 / (0.12 * (peak - newPeak) + 1.0);
    float3 outLinear = lerp(compressed, float3(newPeak, newPeak, newPeak), g * 0.25);
    return outLinear * paperWhiteNits;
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
    float maxRatio = max(g_PeakNits / max(g_PaperWhiteNits, 80.0), 1.0);

    // Apply Exposure, Contrast (around 18% mid-grey), and Luminance-Preserving Saturation first
    scene *= g_ExposureScale;
    scene = max(0.18 * pow(max(scene / 0.18, 1e-6), g_Contrast), 0.0);
    float luma = dot(scene, kRec709Luma);
    scene = max(lerp(float3(luma, luma, luma), scene, g_Saturation), 0.0);

    // Expand post-tonemap linear input into full display HDR luminance range when HDR output is active
    if (g_InputIsLinearHdr == 0 && g_EnableAutoHdrExpand != 0 && g_OutputMode != 0)
    {
        scene = ExpandToHdrRange(scene, maxRatio);
    }

    // Map linear scene light -> linear Rec.709 nits (only 2 curated HDR tone mappers)
    float3 sceneNits;
    if (g_OutputMode == 0 && g_InputIsLinearHdr == 0)
    {
        // SDR mode with already-tonemapped input: avoid double tonemapping
        sceneNits = saturate(scene) * g_PaperWhiteNits;
    }
    else if (g_ToneMapper == 0)
    {
        sceneNits = ToneMapAcesHDR(scene, g_PaperWhiteNits, g_PeakNits);
    }
    else
    {
        sceneNits = ToneMapNeutralHDR(scene, g_PaperWhiteNits, g_PeakNits);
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
