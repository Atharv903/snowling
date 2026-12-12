#include "common.hlsli"

// Flake instance layout (32 bytes, 16-byte aligned)
struct FlakeInstance
{
    float2 basePosNorm;   // [0..1) normalized starting position
    float  speedDip;      // Fall speed in DIP/s
    float  sizeDip;       // Diameter in DIPs
    float  swayAmpDip;    // Sway amplitude in DIPs
    float  swayFreq;      // Sway angular freq (rad/s)
    float  phase;         // Phase & random seed [0..2pi)
    uint   packedMeta;    // bits 0..1: sprite idx (0=dot, 1=crystal, 2=bokeh), bits 2..3: layer (0=far,1=mid,2=near), bits 8..15: alpha (0..255)
};

StructuredBuffer<FlakeInstance> g_flakes : register(t0);
Texture2D<float4> g_flakeAtlas : register(t1);
SamplerState g_linearClamp : register(s0);

struct VSOut
{
    float4 pos       : SV_POSITION;
    float2 uv        : TEXCOORD0;
    float4 color     : COLOR0;
};

// Quad corners for SV_VertexID 0..3 (TriangleStrip)
static const float2 kQuadCorners[4] = {
    float2(-0.5, -0.5),
    float2( 0.5, -0.5),
    float2(-0.5,  0.5),
    float2( 0.5,  0.5)
};

// 2x2 atlas sub-rect offsets (0=dot, 1=crystal, 2=bokeh)
static const float2 kAtlasOrigins[4] = {
    float2(0.0, 0.0),
    float2(0.5, 0.0),
    float2(0.0, 0.5),
    float2(0.5, 0.5)
};

VSOut VSMain(uint vertId : SV_VertexID, uint instId : SV_InstanceID)
{
    FlakeInstance f = g_flakes[instId];

    uint spriteIdx = f.packedMeta & 0x3u;
    uint layerIdx  = (f.packedMeta >> 2) & 0x3u;
    float baseAlpha = ((f.packedMeta >> 8) & 0xFFu) / 255.0;

    // Depth parallax factor for wind: FAR=0.35, MID=0.75, NEAR=1.25
    float windScale = (layerIdx == 0u) ? 0.35 : ((layerIdx == 1u) ? 0.75 : 1.25);

    // Analytic wrapping position in DIPs
    float margin = f.sizeDip + 32.0;
    float wrapW = g_viewportDip.x + margin * 2.0;
    float wrapH = g_viewportDip.y + margin * 2.0;

    float x = f.basePosNorm.x * wrapW
            + g_windOffsetDip.x * windScale
            + sin(g_time * f.swayFreq + f.phase) * f.swayAmpDip;

    float y = f.basePosNorm.y * wrapH
            + g_time * f.speedDip;

    // Wrap cleanly into [-margin, viewport + margin)
    x = fmod(fmod(x, wrapW) + wrapW, wrapW) - margin;
    y = fmod(fmod(y, wrapH) + wrapH, wrapH) - margin;

    float2 posDip = float2(x, y);

    // Cursor swirl (within ~90 DIP of pointer)
    if (g_swirlEnabled > 0.5)
    {
        float2 toFlake = posDip - g_cursorDip;
        float dist = length(toFlake);
        const float swirlRadius = 90.0;
        if (dist > 0.001 && dist < swirlRadius)
        {
            float t = 1.0 - (dist / swirlRadius);
            float falloff = t * t * (3.0 - 2.0 * t); // smoothstep
            float2 radial = toFlake / dist;
            float2 tangent = float2(-radial.y, radial.x);
            posDip += (radial * 24.0 + tangent * 18.0) * falloff;
        }
    }

    // Slow rotation for crystal flakes
    float2 localCorner = kQuadCorners[vertId];
    float2 uvLocal = localCorner + 0.5;
    if (spriteIdx == 1u)
    {
        float ang = g_time * (0.4 + 0.3 * sin(f.phase)) + f.phase;
        float c = cos(ang);
        float s = sin(ang);
        localCorner = float2(localCorner.x * c - localCorner.y * s,
                             localCorner.x * s + localCorner.y * c);
    }

    float2 finalDip = posDip + localCorner * f.sizeDip;

    // Convert DIPs to NDC
    float2 ndc;
    ndc.x = (finalDip.x / g_viewportDip.x) * 2.0 - 1.0;
    ndc.y = 1.0 - (finalDip.y / g_viewportDip.y) * 2.0;

    // Gentle twinkle on FAR flakes
    float twinkle = 1.0;
    if (layerIdx == 0u)
    {
        twinkle = 0.8 + 0.2 * sin(g_time * 2.6 + f.phase * 5.0);
    }

    VSOut o;
    o.pos = float4(ndc, 0.0, 1.0);
    o.uv  = kAtlasOrigins[spriteIdx] + uvLocal * 0.5;
    o.color = float4(1.0, 1.0, 1.0, baseAlpha * twinkle);
    return o;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    float4 tex = g_flakeAtlas.Sample(g_linearClamp, input.uv);
    // Atlas is stored premultiplied; scale all channels by instance alpha
    return tex * input.color.a;
}

// Dynamic CPU-simulated flakes & transient particles (landing flakes, poof, shed, shards, droplets)
struct DynFlakeInstance
{
    float2 posDip;
    float  sizeDip;
    float  rotRad;
    float4 colorRgba; // straight RGB + alpha
    uint   spriteIdx; // 0=dot, 1=crystal, 2=bokeh, 3=sparkle/shard
    float3 pad;
};

StructuredBuffer<DynFlakeInstance> g_dynFlakes : register(t2);

VSOut VSDynMain(uint vertId : SV_VertexID, uint instId : SV_InstanceID)
{
    DynFlakeInstance f = g_dynFlakes[instId];
    float2 localCorner = kQuadCorners[vertId];
    float2 uvLocal = localCorner + 0.5;

    if (f.rotRad != 0.0)
    {
        float c = cos(f.rotRad);
        float s = sin(f.rotRad);
        localCorner = float2(localCorner.x * c - localCorner.y * s,
                             localCorner.x * s + localCorner.y * c);
    }

    float2 finalDip = f.posDip + localCorner * f.sizeDip;
    float2 ndc;
    ndc.x = (finalDip.x / g_viewportDip.x) * 2.0 - 1.0;
    ndc.y = 1.0 - (finalDip.y / g_viewportDip.y) * 2.0;

    uint sp = f.spriteIdx & 0x3u;
    VSOut o;
    o.pos   = float4(ndc, 0.0, 1.0);
    o.uv    = kAtlasOrigins[sp] + uvLocal * 0.5;
    o.color = f.colorRgba;
    return o;
}

float4 PSDynMain(VSOut input) : SV_TARGET
{
    float4 tex = g_flakeAtlas.Sample(g_linearClamp, input.uv);
    // Tint core while preserving premultiplied alpha
    return float4(tex.rgb * input.color.rgb, tex.a) * input.color.a;
}
