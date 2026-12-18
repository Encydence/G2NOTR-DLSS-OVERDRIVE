// ============================================================================
// G2NOTR-DLSS-OVERDRIVE: Native D3D12 HDR Mastering & UI Compositing Shader
// Profile: cs_5_1 (runtime-compiled in G2_DLSS_Host64.exe)
// Supports:
//   - scRGB FP16 (Linear Rec.709, 1.0 = 80 nits)
//   - HDR10 PQ   (Rec.2020 + SMPTE ST.2084 PQ EOTF^-1)
//   - SDR        (sRGB G2.2 Rec.709 fallback)
// Outputs dual textures: HUD-less HDR (u0 for DLSS-FG) & Final Composite (u1)
// ============================================================================

cbuffer HdrMasterCB : register(b0)
{
    uint  g_Width;
    uint  g_Height;
    uint  g_OutputMode;
    uint  g_ToneMapper;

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

float3 AutoHdrExpand(float3 linearRgb, float maxRatio)
{
    float lum = dot(linearRgb, kRec709Luma);
    if (lum <= 0.65) return linearRgb;
    float t = saturate((lum - 0.65) / 0.35);
    float boost = 1.0 + (maxRatio - 1.0) * (t * t * t) * 0.45;
    return linearRgb * boost;
}

float3 ToneMapAcesHDR(float3 x, float paperWhiteNits, float peakNits)
{
    float maxRatio = max(peakNits / max(paperWhiteNits, 80.0), 1.0);
    float lum = max(dot(x, kRec709Luma), 1e-6);
    float filmicLum = (lum * (2.51 * lum + 0.03)) / (lum * (2.43 * lum + 0.59) + 0.14);
    float hdrShoulder = (lum * (1.0 + lum / (maxRatio * maxRatio))) / (1.0 + lum / maxRatio);
    float blend = saturate((lum - 0.5) / 1.5);
    float targetLum = lerp(filmicLum, min(hdrShoulder, maxRatio), blend);
    return min(x * (targetLum / lum), maxRatio) * paperWhiteNits;
}

float3 ToneMapNeutralHDR(float3 x, float paperWhiteNits, float peakNits)
{
    float maxRatio = max(peakNits / max(paperWhiteNits, 80.0), 1.0);
    float startCompression = 0.80 * maxRatio;
    float peak = max(x.r, max(x.g, x.b));
    if (peak <= startCompression) return x * paperWhiteNits;
    float d = maxRatio - startCompression;
    float newPeak = maxRatio - (d * d) / (peak + d - startCompression);
    float3 compressed = x * (newPeak / max(peak, 1e-6));
    float g = 1.0 - 1.0 / (0.15 * (peak - newPeak) + 1.0);
    return lerp(compressed, float3(newPeak, newPeak, newPeak), g * 0.35) * paperWhiteNits;
}

float3 ToneMapReinhardPeak(float3 x, float paperWhiteNits, float peakNits)
{
    float maxRatio = max(peakNits / max(paperWhiteNits, 80.0), 1.0);
    float lum = max(dot(x, kRec709Luma), 1e-6);
    float newLum = (lum * (1.0 + lum / (maxRatio * maxRatio))) / (1.0 + lum);
    return min(x * (newLum / lum), maxRatio) * paperWhiteNits;
}

float3 EncodeDisplayOutput(float3 linearRec709Nits)
{
    linearRec709Nits = max(linearRec709Nits, g_MinNits);
    if (g_OutputMode == 1)
    {
        return linearRec709Nits / 80.0;
    }
    else if (g_OutputMode == 2)
    {
        return LinearNitsToPQ(max(Rec709ToRec2020(linearRec709Nits), 0.0));
    }
    return LinearToSrgb(saturate(linearRec709Nits / max(g_PaperWhiteNits, 80.0)));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= g_Width || dtid.y >= g_Height) return;

    int3 coord = int3(dtid.xy, 0);
    uint srcW = g_Width, srcH = g_Height;
    g_SceneColor.GetDimensions(srcW, srcH);

    int3 sceneCoord = coord;
    if (srcW != g_Width || srcH != g_Height)
    {
        uint2 mapped = uint2((dtid.x * srcW) / max(g_Width, 1u), (dtid.y * srcH) / max(g_Height, 1u));
        sceneCoord = int3(min(mapped, uint2(srcW - 1, srcH - 1)), 0);
    }

    float3 scene = max(g_SceneColor.Load(sceneCoord).rgb, 0.0);
    float maxRatio = max(g_PeakNits / max(g_PaperWhiteNits, 80.0), 1.0);
    if (g_InputIsLinearHdr == 0 && g_EnableAutoHdrExpand != 0 && g_OutputMode != 0)
    {
        scene = AutoHdrExpand(scene, maxRatio);
    }

    scene *= g_ExposureScale;
    scene = max(0.18 * pow(max(scene / 0.18, 1e-6), g_Contrast), 0.0);
    float luma = dot(scene, kRec709Luma);
    scene = max(lerp(float3(luma, luma, luma), scene, g_Saturation), 0.0);

    float3 sceneNits;
    if (g_ToneMapper == 0)      sceneNits = min(scene * g_PaperWhiteNits, g_PeakNits);
    else if (g_ToneMapper == 1) sceneNits = ToneMapAcesHDR(scene, g_PaperWhiteNits, g_PeakNits);
    else if (g_ToneMapper == 2) sceneNits = ToneMapNeutralHDR(scene, g_PaperWhiteNits, g_PeakNits);
    else                        sceneNits = ToneMapReinhardPeak(scene, g_PaperWhiteNits, g_PeakNits);

    g_OutHudless[dtid.xy] = float4(EncodeDisplayOutput(sceneNits), 1.0);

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

    g_OutFinal[dtid.xy] = float4(EncodeDisplayOutput(finalNits), 1.0);
}
