// ============================================================================
// G2NOTR-DLSS-OVERDRIVE: D3D11 Camera + Per-Object Motion Vector Compute Shader
// Profile: cs_5_0 (runtime-compiled in G2_DLSS_Bridge32.dll)
// ============================================================================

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
    uint depthW = g_Width, depthH = g_Height;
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

    if (g_CopyColorInShader != 0)
    {
        float4 col = g_SrcColor.Load(coord);
        if (g_InputIsLinearHdr == 0)
        {
            col.rgb = SrgbToLinear(max(col.rgb, 0.0));
        }
        g_DstColor[dtid.xy] = col;
    }

    float2 uv = (float2(dtid.xy) + 0.5) / float2(g_Width, g_Height);
    float2 ndcCur = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    float2 mvUV = float2(0.0, 0.0);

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
        float4 curClip = float4(ndcCur, depth, 1.0);
        float4 prevClip = mul(curClip, g_ClipToPrevClip);
        if (abs(prevClip.w) > 1e-6)
        {
            float2 prevNdc = prevClip.xy / prevClip.w;
            float2 prevUV = float2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5);
            mvUV = prevUV - uv;
        }
    }

    g_DstMVec[dtid.xy] = clamp(mvUV, float2(-2.0, -2.0), float2(2.0, 2.0));
}
