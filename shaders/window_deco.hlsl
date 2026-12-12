#include "common.hlsli"

// Unified per-window & screen-edge decoration instance (mound, frost, icicle, screen frost)
struct DecoInstance
{
    float4 rectDip;     // left, top, right, bottom in monitor DIPs
    float4 params0;     // type-specific:
                        //   0 (Mound):  x=hmRowV, y=hmWidthColsNorm, z=maxHeightDip, w=cornerRadiusDip
                        //   1 (Frost):  x=frostLevel, y=thawProgress, z=cornerRadiusDip, w=unused
                        //   2 (Icicle): x=widthDip, y=lengthDip, z=tipDropProgress, w=unused
                        //   3 (ScrFrost): x=screenFrostLevel, y=maxDepthDip, z=unused, w=unused
    uint   decoType;    // 0=Mound, 1=WindowFrost, 2=Icicle, 3=ScreenFrost
    uint   flags;       // bit 0: sparklesEnabled
    float2 params1;     // Mound: x=winLeftDip, y=ledgeWidthDip
};

StructuredBuffer<DecoInstance> g_decos : register(t0);
Texture2D<float>               g_heightmap   : register(t1);
Texture2D<float4>              g_frostStrip0 : register(t2);
Texture2D<float2>              g_wipeMask    : register(t3);
SamplerState                   g_linearClamp : register(s0);
SamplerState                   g_linearWrap  : register(s1);

struct VSOut
{
    float4 pos       : SV_POSITION;
    float2 posDip    : TEXCOORD0;
    float2 localUv   : TEXCOORD1;
    nointerpolation uint instId : TEXCOORD2;
};

static const float2 kQuad[4] = {
    float2(0.0, 0.0),
    float2(1.0, 0.0),
    float2(0.0, 1.0),
    float2(1.0, 1.0)
};

VSOut VSMain(uint vertId : SV_VertexID, uint instId : SV_InstanceID)
{
    DecoInstance d = g_decos[instId];
    float2 q = kQuad[vertId];
    float2 dip = lerp(d.rectDip.xy, d.rectDip.zw, q);

    VSOut o;
    o.pos = float4(
        (dip.x / g_viewportDip.x) * 2.0 - 1.0,
        1.0 - (dip.y / g_viewportDip.y) * 2.0,
        0.0, 1.0);
    o.posDip  = dip;
    o.localUv = q;
    o.instId  = instId;
    return o;
}

float4 RenderMound(VSOut input, DecoInstance d)
{
    // rectDip.y is top of quad, rectDip.w is ledgeY + 4.0 (contact shadow margin)
    float ledgeY = d.rectDip.w - 4.0;
    float localX = input.posDip.x - d.params1.x;
    float ledgeW = max(1.0, d.params1.y);

    // Sample heightmap row (2048 cols * 2 DIP = 4096 DIP span)
    float u = (localX / 4096.0);
    float h = g_heightmap.SampleLevel(g_linearClamp, float2(u, d.params0.x), 0);

    // Taper ends smoothly inside Win11 corner radius
    float cornerR = d.params0.w;
    if (cornerR > 0.5)
    {
        float distEnd = min(localX, ledgeW - localX);
        float endTaper = saturate(distEnd / cornerR);
        h *= smoothstep(0.0, 1.0, endTaper);
    }

    float4 outCol = float4(0.0, 0.0, 0.0, 0.0);
    if (h >= 0.15)
    {
        // Distance above ledge top (+ = up into snow, - = down into contact shadow)
        float dy = ledgeY - input.posDip.y;

        if (dy < 0.0)
        {
            // Contact shadow right below ledge top (#A9BDD6 @ 0.5)
            float shadowAlpha = (1.0 - saturate(-dy / 3.2)) * saturate(h / 4.0) * 0.50;
            outCol = Premultiply(float3(0.663, 0.741, 0.839), shadowAlpha);
        }
        else
        {
            // 1-px antialiased top edge of snow mound
            float cov = saturate(0.5 + (h - dy) * g_dpiScale);
            if (cov > 0.001)
            {
                // Vertical gradient: highlight #F7FBFF at top-left, body #E3EDF8, subtle bottom blue shadow
                float heightNorm = saturate(dy / max(1.0, h));
                float3 colHighlight = float3(0.969, 0.984, 1.000); // #F7FBFF
                float3 colBody      = float3(0.890, 0.929, 0.973); // #E3EDF8
                float3 colShadow    = float3(0.663, 0.741, 0.839); // #A9BDD6

                float3 rgb = lerp(colBody, colHighlight, smoothstep(0.55, 0.96, heightNorm));
                rgb = lerp(rgb, colShadow, (1.0 - smoothstep(0.0, 0.28, heightNorm)) * 0.25);

                // Faint snow grain
                float grain = (Hash21(floor(input.posDip * 0.8)) - 0.5) * 0.035;
                rgb = saturate(rgb + grain);

                // Shader-driven sparkle glints
                if ((d.flags & 1u) != 0u)
                {
                    float2 cell = floor(input.posDip / 10.0);
                    float seed = Hash21(cell);
                    if (seed > 0.965)
                    {
                        float pulse = pow(max(0.0, sin(g_time * (2.5 + seed * 3.0) + seed * 40.0)), 14.0);
                        rgb = lerp(rgb, float3(1.0, 1.0, 1.0), pulse * 0.9);
                    }
                }

                outCol = Premultiply(rgb, cov);
            }
        }
    }
    return outCol;
}

float4 RenderWindowFrost(VSOut input, DecoInstance d)
{
    float4 outCol = float4(0.0, 0.0, 0.0, 0.0);
    float frostLevel = d.params0.x;
    float thawProg   = d.params0.y;
    if (frostLevel > 0.005)
    {
        float2 size = max(float2(1.0, 1.0), d.rectDip.zw - d.rectDip.xy);
        float2 p = input.posDip - d.rectDip.xy;

        float dLeft   = p.x;
        float dRight  = size.x - p.x;
        float dTop    = p.y;
        float dBottom = size.y - p.y;

        float minHoriz = min(dLeft, dRight);
        float minVert  = min(dTop, dBottom);
        float edgeDist = min(minHoriz, minVert);
        float maxReach = lerp(28.0, 48.0, frostLevel);
        if (edgeDist <= maxReach)
        {
            // Radial thaw from top titlebar center on focus
            float thawMask = 1.0;
            if (thawProg > 0.001)
            {
                float2 titleCenter = float2(size.x * 0.5, 16.0);
                float maxR = length(size);
                float thawR = thawProg * maxR * 1.15;
                float distFromTitle = length(p - titleCenter);
                thawMask = smoothstep(thawR - 40.0, thawR + 10.0, distFromTitle);
            }

            // Map nearest window edge into the dendritic hoarfrost strip
            float along = (minVert < minHoriz) ? p.x : p.y;
            float u = frac(along / (maxReach * 16.0) + Hash11(d.rectDip.x * 0.13 + d.rectDip.y * 0.07));
            float v = saturate(edgeDist / maxReach);
            float4 strip = g_frostStrip0.SampleLevel(g_linearClamp, float2(u, v), 0);

            float2 nxy = strip.xy * 2.0 - 1.0;
            if (dBottom < dTop && minVert < minHoriz) nxy.y = -nxy.y;
            if (minHoriz <= minVert) nxy = (dLeft < dRight) ? float2(nxy.y, nxy.x) : float2(-nxy.y, nxy.x);

            float3 N = normalize(float3(nxy, 0.65));
            float thick = strip.z;
            float arr = strip.w;

            // Bottom & corners freeze slightly earlier/thicker
            float cornerBoost = saturate(1.0 - length(float2(minHoriz, minVert)) / (maxReach * 1.3));
            float growth = saturate(frostLevel + cornerBoost * 0.18 + (dBottom < 48.0 ? 0.10 : 0.0));

            float2 monUv = input.posDip / g_viewportDip;
            float wipeDebt = g_wipeMask.SampleLevel(g_linearClamp, monUv, 0).r;
            float effGrowth = saturate(growth - wipeDebt);

            float vis = smoothstep(arr - 0.025, arr + 0.008, effGrowth);
            float ndotl = saturate(dot(N, normalize(float3(-0.62, -0.72, 0.58))));
            float3 rgb = lerp(float3(0.498, 0.612, 0.753), float3(0.957, 0.980, 1.000), smoothstep(0.1, 0.85, ndotl));

            float edgeFade = 1.0 - smoothstep(maxReach * 0.80, maxReach, edgeDist);
            float alpha = saturate(thick * vis * thawMask * edgeFade * g_frostFade * 0.30);
            outCol = Premultiply(rgb, alpha);
        }
    }
    return outCol;
}

float4 RenderIcicle(VSOut input, DecoInstance d)
{
    float4 outCol = float4(0.0, 0.0, 0.0, 0.0);
    float halfW    = d.params0.x * 0.5;
    float len      = d.params0.y;
    float dropProg = d.params0.z;

    float2 origin = float2((d.rectDip.x + d.rectDip.z) * 0.5, d.rectDip.y);
    float2 q = input.posDip - origin;

    if (q.y >= 0.0 && len >= 1.0)
    {
        // Tapered SDF cone with gentle organic ripple
        float t = saturate(q.y / len);
        float ripple = 1.0 + 0.12 * sin(t * 14.0 + origin.x);
        float radiusAtY = max(0.35, halfW * pow(1.0 - t, 0.78) * ripple);
        float distCone = abs(q.x) - radiusAtY;
        if (q.y > len)
        {
            distCone = length(float2(q.x, q.y - len)) - 0.35;
        }
        float cov = saturate(0.5 - distCone * g_dpiScale);

        // Tiny tip droplet forming
        float dropR = lerp(0.0, 1.35, dropProg);
        float distDrop = length(q - float2(0.0, len + dropR * 0.7)) - dropR;
        float dropCov = (dropProg > 0.15) ? saturate(0.5 - distDrop * g_dpiScale) : 0.0;

        float alpha = saturate(max(cov * 0.82, dropCov * 0.75));
        if (alpha > 0.001)
        {
            // #CFE6F7 translucent light blue with white highlight along upper-left edge
            float3 baseIce = lerp(float3(0.812, 0.902, 0.969), float3(0.663, 0.741, 0.839), t * 0.35);
            float hiLine = saturate(1.0 - abs((q.x / max(0.5, radiusAtY)) + 0.35) * 3.5) * (1.0 - t * 0.4);
            float3 rgb = lerp(baseIce, float3(1.0, 1.0, 1.0), hiLine * 0.75);
            if (dropCov > cov)
            {
                rgb = float3(0.92, 0.96, 1.0);
            }
            outCol = Premultiply(rgb, alpha);
        }
    }
    return outCol;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    DecoInstance d = g_decos[input.instId];
    if (d.decoType == 0u) return RenderMound(input, d);
    if (d.decoType == 1u) return RenderWindowFrost(input, d);
    return RenderIcicle(input, d);
}
