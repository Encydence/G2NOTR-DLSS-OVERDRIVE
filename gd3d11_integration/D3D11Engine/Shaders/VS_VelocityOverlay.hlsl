// ============================================================================
// Optional Per-Object Dynamic Velocity Pass for SaiyansKing/GD3D11
//
// Attach this vertex/pixel shader pair (or MRT SV_Target1 on GBuffer pass)
// when rendering dynamic skeletal NPCs / monsters / moving VOBs so DLSS SR
// and DLSS Frame Generation receive exact per-pixel skeletal motion vectors
// in addition to camera depth reprojection!
//
// Output format: DXGI_FORMAT_R16G16_FLOAT (UV delta: prevUV - curUV)
// ============================================================================

cbuffer DynamicVelocityCB : register(b4)
{
    row_major float4x4 g_WorldCur;
    row_major float4x4 g_WorldPrev;
    row_major float4x4 g_ViewProjCurUnjittered;
    row_major float4x4 g_ViewProjPrevUnjittered;
};

struct VS_INPUT_VEL
{
    float3 Position : POSITION;
};

struct VS_OUTPUT_VEL
{
    float4 ClipPos     : SV_POSITION;
    float4 CurClipPos  : TEXCOORD0;
    float4 PrevClipPos : TEXCOORD1;
};

VS_OUTPUT_VEL VSMainVelocity(VS_INPUT_VEL input)
{
    VS_OUTPUT_VEL o;
    float4 worldCur  = mul(float4(input.Position, 1.0), g_WorldCur);
    float4 worldPrev = mul(float4(input.Position, 1.0), g_WorldPrev);

    o.CurClipPos  = mul(worldCur, g_ViewProjCurUnjittered);
    o.PrevClipPos = mul(worldPrev, g_ViewProjPrevUnjittered);
    o.ClipPos     = o.CurClipPos;
    return o;
}

float2 PSMainVelocity(VS_OUTPUT_VEL input) : SV_TARGET
{
    float2 curNdc  = input.CurClipPos.xy  / max(abs(input.CurClipPos.w),  1e-6);
    float2 prevNdc = input.PrevClipPos.xy / max(abs(input.PrevClipPos.w), 1e-6);

    float2 curUV  = float2(curNdc.x  * 0.5 + 0.5, 0.5 - curNdc.y  * 0.5);
    float2 prevUV = float2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5);

    // Streamline UV velocity convention: current -> previous pixel
    return prevUV - curUV;
}
