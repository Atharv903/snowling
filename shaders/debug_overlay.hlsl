#include "common.hlsli"

struct DebugVertex
{
    float2 posDip : POSITION;
    float2 uv     : TEXCOORD0;
    float4 color  : COLOR0; // straight RGBA; PS outputs premultiplied
};

Texture2D<float> g_fontAtlas : register(t0);
SamplerState g_pointClamp : register(s0);

struct VSOut
{
    float4 pos   : SV_POSITION;
    float2 uv    : TEXCOORD0;
    float4 color : COLOR0;
};

VSOut VSMain(DebugVertex v)
{
    VSOut o;
    o.pos = float4(
        (v.posDip.x / g_viewportDip.x) * 2.0 - 1.0,
        1.0 - (v.posDip.y / g_viewportDip.y) * 2.0,
        0.0, 1.0);
    o.uv    = v.uv;
    o.color = v.color;
    return o;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    // uv.x < 0 means solid untextured quad
    float cov = (input.uv.x < 0.0) ? 1.0 : g_fontAtlas.Sample(g_pointClamp, input.uv);
    float a = input.color.a * cov;
    return float4(input.color.rgb * a, a);
}
