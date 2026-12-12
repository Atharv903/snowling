#include "common.hlsli"

struct FrostEdgeInstance
{
    float4 rectDip;      // left, top, right, bottom of quad in monitor DIPs
    float4 randOffsets;  // uOff0, uOff1, maxDepthDip, shorterSideDip
    float4 edgeMeta;     // taskbarTopDip, hasBottomTaskbar (0/1), unused, unused
    uint   edgeMask;     // bit0=Left, bit1=Right, bit2=Top, bit3=Bottom
    uint3  pad;
};

StructuredBuffer<FrostEdgeInstance> g_edges : register(t0);
Texture2D<float4> g_strip0   : register(t1); // RG=normal xy, B=thickness, A=arrivalTime
Texture2D<float4> g_strip1   : register(t2);
Texture2D<float>  g_grain    : register(t3); // 256x256 R8 micro-crystal grain
Texture2D<float2> g_wipeMask : register(t4); // 1/8-res R=wipeDebt, G=squeegeeRidge
SamplerState      g_wrapClamp : register(s0); // Wrap U, Clamp V
SamplerState      g_wrapAll   : register(s1); // Wrap U & V
SamplerState      g_clampAll  : register(s2); // Clamp U & V

struct VSOut
{
    float4 pos    : SV_POSITION;
    float2 posDip : TEXCOORD0;
    nointerpolation uint instId : TEXCOORD1;
};

static const float2 kQuad[4] = {
    float2(0.0, 0.0),
    float2(1.0, 0.0),
    float2(0.0, 1.0),
    float2(1.0, 1.0)
};

VSOut VSMain(uint vertId : SV_VertexID, uint instId : SV_InstanceID)
{
    FrostEdgeInstance e = g_edges[instId];
    float2 dip = lerp(e.rectDip.xy, e.rectDip.zw, kQuad[vertId]);

    VSOut o;
    o.pos = float4(
        (dip.x / g_viewportDip.x) * 2.0 - 1.0,
        1.0 - (dip.y / g_viewportDip.y) * 2.0,
        0.0, 1.0);
    o.posDip = dip;
    o.instId = instId;
    return o;
}

float3 SrgbToLinear(float3 c)
{
    return c * c;
}

float3 LinearToSrgb(float3 c)
{
    return sqrt(max(c, 0.0));
}

// Interleaved gradient noise for banding-free 8-bit output
float InterleavedGradientNoise(float2 pixelPos)
{
    float3 magic = float3(0.06711056, 0.00583715, 52.9829189);
    return frac(magic.z * frac(dot(pixelPos, magic.xy)));
}

// Samples dual-seed strips with a sharp spatial switch (only blending in narrow 15% seam)
// so crystal spines never double-expose and 85% of pixels read only 1 texture.
float4 SampleBlendedStrip(float alongDip, float distDip, float maxDepthDip, float uOff0, float uOff1)
{
    float stripLenDip = maxDepthDip * 16.0; // 4096:256 = 16:1 isotropic aspect
    float v = saturate(distDip / max(1.0, maxDepthDip));
    float lod = clamp(log2(256.0 / max(1.0, maxDepthDip)) - 0.4, 0.0, 3.0);
    float blendMask = smoothstep(0.42, 0.58, 0.5 + 0.5 * sin(alongDip * 0.0085 + uOff0 * 6.2831));

    float4 outS = float4(0.5, 0.5, 0.0, 1.0);
    if (blendMask <= 0.001)
    {
        outS = g_strip0.SampleLevel(g_wrapClamp, float2(alongDip / stripLenDip + uOff0, v), lod);
    }
    else if (blendMask >= 0.999)
    {
        outS = g_strip1.SampleLevel(g_wrapClamp, float2(alongDip / stripLenDip + uOff1, v), lod);
    }
    else
    {
        float4 s0 = g_strip0.SampleLevel(g_wrapClamp, float2(alongDip / stripLenDip + uOff0, v), lod);
        float4 s1 = g_strip1.SampleLevel(g_wrapClamp, float2(alongDip / stripLenDip + uOff1, v), lod);
        float w0 = (1.0 - blendMask) * (0.35 + s0.z);
        float w1 = blendMask * (0.35 + s1.z);
        float normT = w1 / max(1e-4, w0 + w1);

        outS.xy = lerp(s0.xy, s1.xy, normT);
        outS.z  = max(s0.z * (1.0 - blendMask * 0.25), s1.z * (0.75 + blendMask * 0.25));
        outS.w  = lerp(s0.w, s1.w, blendMask * 0.6) * 0.55 + min(s0.w, s1.w) * 0.45;
    }
    return outS;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    FrostEdgeInstance e = g_edges[input.instId];
    float2 p = input.posDip;
    float maxDepth = max(1.0, e.randOffsets.z);
    float shorterSide = max(1.0, e.randOffsets.w);
    float bottomAnchor = e.edgeMeta.x;
    float uOff0 = e.randOffsets.x;
    float uOff1 = e.randOffsets.y;

    bool hasL = (e.edgeMask & 1u) != 0u;
    bool hasR = (e.edgeMask & 2u) != 0u;
    bool hasT = (e.edgeMask & 4u) != 0u;
    bool hasB = (e.edgeMask & 8u) != 0u;

    // Sample horizontal strip (Top or Bottom) if active
    float3 hN = float3(0, 0, 1);
    float  hThick = 0.0;
    float  hArr = 1.0;
    float  hDist = 1e5;
    if (hasT || hasB)
    {
        hDist = hasT ? p.y : (bottomAnchor - p.y);
        float4 s = SampleBlendedStrip(p.x, hDist, maxDepth, uOff0, uOff1);
        float2 nxy = s.xy * 2.0 - 1.0;
        if (hasB) nxy.y = -nxy.y;
        hN = normalize(float3(nxy, 0.65));
        hThick = s.z;
        hArr   = s.w;
    }

    // Sample vertical strip (Left or Right) if active
    float3 vN = float3(0, 0, 1);
    float  vThick = 0.0;
    float  vArr = 1.0;
    float  vDist = 1e5;
    if (hasL || hasR)
    {
        vDist = hasL ? p.x : (g_viewportDip.x - p.x);
        float4 s = SampleBlendedStrip(p.y, vDist, maxDepth, uOff0 + 0.37, uOff1 + 0.61);
        float2 nxy = s.xy * 2.0 - 1.0;
        // Rotate strip-space normal to Left/Right edge orientation
        float2 rotN = hasL ? float2(nxy.y, nxy.x) : float2(-nxy.y, nxy.x);
        vN = normalize(float3(rotN, 0.65));
        vThick = s.z;
        vArr   = s.w;
    }

    // Combine horizontal and vertical strips in corners seamlessly (zero quad-edge seam)
    float thick = 0.0;
    float arr = 1.0;
    float3 N = float3(0, 0, 1);
    float minDist = min(hDist, vDist);

    if ((hasT || hasB) && (hasL || hasR))
    {
        float cornerW = saturate(1.0 - max(hDist, vDist) / maxDepth);
        cornerW = cornerW * cornerW;
        float screenT = 1.0 - (1.0 - hThick) * (1.0 - vThick);
        thick = saturate(screenT + cornerW * 0.14);
        // Corners act as cold bridges cleanly fading into edge strips at maxDepth
        arr   = min(hArr, vArr) * (1.0 - 0.14 * cornerW);
        float wH = hThick + 0.01;
        float wV = vThick + 0.01;
        N = normalize(hN * wH + vN * wV);
    }
    else if (hasT || hasB)
    {
        thick = hThick;
        arr   = hArr;
        N     = hN;
    }
    else
    {
        thick = vThick;
        arr   = vArr;
        N     = vN;
    }

    // Cursor wipe mask (1/8 res): R = wipeDebt, G = squeegeeRidge
    float2 monUv = p / g_viewportDip;
    float2 wipeData = g_wipeMask.SampleLevel(g_clampAll, monUv, 0);
    float wipeDebt = wipeData.r;
    float squeegeeRidge = wipeData.g;

    // Debug views (1=Height, 2=Normals, 3=Arrival, 4=WipeMask)
    if (g_frostDebugMode > 0.5)
    {
        if (g_frostDebugMode < 1.5)
        {
            return Premultiply(thick.xxx, 0.92);
        }
        if (g_frostDebugMode < 2.5)
        {
            return Premultiply(N * 0.5 + 0.5, 0.92);
        }
        if (g_frostDebugMode < 3.5)
        {
            // Heat map: 0=blue -> 0.5=cyan/yellow -> 1=red
            float3 heat = saturate(float3(arr * 2.0 - 0.5, 1.0 - abs(arr * 2.0 - 1.0), 1.5 - arr * 2.0));
            return Premultiply(heat, 0.90);
        }
        return Premultiply(float3(wipeDebt, squeegeeRidge, 0.15), 0.85);
    }

    // Early-out before grain & lighting ALU for unfrozen / fully wiped pixels
    float quickGrowth = saturate(g_screenFrost - wipeDebt);
    if (quickGrowth <= 0.002 && squeegeeRidge <= 0.02)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    if (arr > quickGrowth + 0.14 && squeegeeRidge <= 0.02)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    // Layer 3: Tileable micro-crystal grain (dual-scale on High, single on Med, off on Low)
    float grainVal = 0.5;
    if (g_qualityLevel >= 1.5)
    {
        float g0 = g_grain.SampleLevel(g_wrapAll, p / 88.0, 0);
        float g1 = g_grain.SampleLevel(g_wrapAll, p / 24.0 + float2(0.31, 0.17), 0);
        grainVal = g0 * 0.55 + g1 * 0.45;
    }
    else if (g_qualityLevel >= 0.5)
    {
        grainVal = g_grain.SampleLevel(g_wrapAll, p / 64.0, 0);
    }

    // Irregular feathery wipe boundary using grain perturbation + dense scraped squeegee ridge
    float wipeWobble = clamp(wipeDebt + (grainVal - 0.5) * 0.22 * step(0.02, wipeDebt), 0.0, 1.0);
    float effectiveGrowth = saturate(g_screenFrost - wipeWobble);
    if (effectiveGrowth <= 0.002 && squeegeeRidge <= 0.02)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    // Squeegee ridge piles frost slightly outward around a wiped perimeter (never inside wiped glass)
    float ridgeAmount = squeegeeRidge * smoothstep(0.02, 0.35, g_screenFrost) * saturate(1.0 - wipeDebt * 1.25);
    effectiveGrowth = saturate(effectiveGrowth + ridgeAmount * 0.28);
    thick = saturate(thick + ridgeAmount * 0.58);

    // Crystal visibility front: texel is frozen when arrivalTime < effectiveGrowth
    float growthMask = smoothstep(arr - 0.022, arr + 0.004, effectiveGrowth);
    if (growthMask <= 0.002 && ridgeAmount <= 0.04)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    // Actively growing crystal tips glow brighter and settle back down
    float tipGlow = saturate(1.0 - max(0.0, effectiveGrowth - arr) / 0.075) * step(arr, effectiveGrowth);

    // Layer 1: Faint irregular condensation haze tied strictly to frozen coastline (no flat band!)
    float edgeBand = 1.0 - smoothstep(0.0, maxDepth * 0.42, minDist);
    float coastPresence = smoothstep(arr - 0.10, arr + 0.05, effectiveGrowth);
    float haze = edgeBand * coastPresence * smoothstep(0.06, 0.40, thick + edgeBand * 0.16) * (1.0 - wipeWobble) * 0.12;

    // Boost crystal relief without pow()
    float crystalShape = sqrt(max(0.0, thick)) * 0.55 + thick * 0.45;

    // Linear-space dual-tone crystal shading with upper-left directional light
    float3 L = normalize(float3(-0.68, -0.78, 0.44));
    float3 V = float3(0.0, 0.0, 1.0);
    float3 H = normalize(L + V);

    float ndotl = saturate(dot(N, L));
    float3 colDeepShadow = SrgbToLinear(float3(0.392, 0.514, 0.678)); // Crisp cool shadow vein on white panes
    float3 colCoolShadow = SrgbToLinear(float3(0.498, 0.612, 0.753)); // #7F9CC0
    float3 colThinTint   = SrgbToLinear(float3(0.749, 0.847, 0.949)); // #BFD8F2
    float3 colBrightIce  = SrgbToLinear(float3(0.957, 0.980, 1.000)); // #F4FAFF

    // Strong dual-tone split across facet orientation so frost reads on #FFFFFF AND dark panes
    float facetLit = smoothstep(0.22, 0.72, ndotl);
    float3 shadowCol = lerp(colDeepShadow, colCoolShadow, smoothstep(0.25, 0.75, crystalShape));
    float3 litFaceCol = lerp(colThinTint, colBrightIce, smoothstep(0.18, 0.68, crystalShape));
    float3 litColor = lerp(shadowCol, litFaceCol, facetLit);

    // Thin bright rim strictly on upper-left lit crystal ridges (keeps shadowed veins cool & legible)
    float slopeMag = length(N.xy);
    float rim = smoothstep(0.20, 0.68, slopeMag) * smoothstep(0.32, 0.82, ndotl);
    litColor += colBrightIce * rim * 0.55;

    // Subtle prismatic fringing on sharp facets (High quality only)
    if (g_qualityLevel >= 1.5)
    {
        float prism = smoothstep(0.38, 0.80, slopeMag) * smoothstep(0.28, 0.82, crystalShape);
        float3 rainbow = float3(
            0.5 + 0.5 * sin(N.x * 6.5 + 0.0),
            0.5 + 0.5 * sin(N.x * 6.5 + 2.1),
            0.5 + 0.5 * sin(N.x * 6.5 + 4.2));
        litColor = lerp(litColor, litColor * (0.86 + 0.28 * rainbow), prism * 0.30);
    }

    // Layer 2 & 4: Tight specular on crystal facets / droplet beads + micro-sparkle glints
    if (g_qualityLevel >= 0.5)
    {
        float spec = pow(saturate(dot(N, H)), 38.0) * (0.45 + 0.55 * crystalShape);
        litColor += float3(1.0, 1.0, 1.0) * spec * 0.85;

        // Micro-crystal twinkling glints
        float glint = smoothstep(0.82, 0.97, grainVal) * (0.45 + 0.55 * ndotl) * crystalShape;
        float twinkle = 0.55 + 0.45 * sin(g_time * 3.2 + floor(p.x / 5.0) * 1.7 + floor(p.y / 5.0) * 2.9);
        litColor += float3(1.0, 1.0, 1.0) * glint * twinkle * 0.78;
    }

    // Growing crystal tip + scraped squeegee rim highlight
    litColor += colBrightIce * (tipGlow * 0.52 + ridgeAmount * 0.35);

    // Alpha from crystal thickness + outer/inner band caps
    // Outer ~1.5% band: alpha up to ~0.45; beyond ~1.5% up to ~7%: alpha <= 0.25
    float outerBandPx = shorterSide * 0.015;
    float bandT = smoothstep(outerBandPx * 0.75, outerBandPx * 1.65, minDist);
    float maxAlphaCap = lerp(0.45, 0.25, bandT);

    // Keep shadowed crystal veins clearly visible (especially on white windows!)
    float crystalAlpha = crystalShape * growthMask * maxAlphaCap;
    crystalAlpha *= lerp(0.82, 1.0, facetLit);
    crystalAlpha = max(crystalAlpha, haze);
    crystalAlpha = max(crystalAlpha, ridgeAmount * maxAlphaCap * 0.85);

    // Taper smoothly to 0 before maxDepth so there's never a hard quad border
    float edgeFadeOut = 1.0 - smoothstep(maxDepth * 0.85, maxDepth, minDist);
    crystalAlpha *= edgeFadeOut * g_frostFade;
    crystalAlpha = clamp(crystalAlpha, 0.0, maxAlphaCap);

    // Taskbar safety cap if any pixel overlaps taskbar region
    if (e.edgeMeta.y > 0.5 && p.y > e.edgeMeta.x)
    {
        crystalAlpha = min(crystalAlpha, 0.15);
    }

    if (crystalAlpha <= 0.002)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float3 srgb = LinearToSrgb(litColor);
    // Triangular dither in [-0.5/255 .. +0.5/255] to prevent 8-bit gradient banding
    float dither = (InterleavedGradientNoise(input.pos.xy) - 0.5) / 255.0;
    srgb = saturate(srgb + dither);
    return Premultiply(srgb, crystalAlpha);
}
