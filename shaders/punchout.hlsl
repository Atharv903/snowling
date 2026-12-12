#include "common.hlsli"

cbuffer PunchoutCB : register(b1)
{
    float4 g_rectDip;       // left, top, right, bottom in monitor DIPs
    float  g_cornerRadius;  // corner radius in DIPs
    float3 g_padPunch;
};

struct VSOut
{
    float4 pos    : SV_POSITION;
    float2 posDip : TEXCOORD0;
};

static const float2 kQuad[4] = {
    float2(0.0, 0.0),
    float2(1.0, 0.0),
    float2(0.0, 1.0),
    float2(1.0, 1.0)
};

VSOut VSMain(uint vertId : SV_VertexID)
{
    float2 q = kQuad[vertId];
    // Expand by 1.5 DIP for clean AA edge
    float2 minP = g_rectDip.xy - 1.5;
    float2 maxP = g_rectDip.zw + 1.5;
    float2 dip  = lerp(minP, maxP, q);

    VSOut o;
    o.pos = float4(
        (dip.x / g_viewportDip.x) * 2.0 - 1.0,
        1.0 - (dip.y / g_viewportDip.y) * 2.0,
        0.0, 1.0);
    o.posDip = dip;
    return o;
}

float SdRoundBox(float2 p, float2 halfSize, float r)
{
    float2 q = abs(p) - halfSize + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    float2 center   = 0.5 * (g_rectDip.xy + g_rectDip.zw);
    float2 halfSize = 0.5 * (g_rectDip.zw - g_rectDip.xy);
    float r = min(g_cornerRadius, min(halfSize.x, halfSize.y));
    float d = SdRoundBox(input.posDip - center, halfSize, r);

    // 1-px AA coverage in physical pixels
    float aa = saturate(0.5 - d * g_dpiScale);
    // Used with SrcBlend=ZERO, DestBlend=INV_SRC_ALPHA -> clears inside to transparent
    return float4(0.0, 0.0, 0.0, aa);
}
