#include "common.hlsli"

// Batched procedural SDF primitive for the Snowman, seasonal hats, Verlet scarf, and stretch bird.
struct SdfPrim
{
    float4 p0;      // Circle: xy=center, z=radius, w=unused
                    // Capsule: xy=a, zw=b
                    // Triangle/Cone (hat): xy=apex, zw=baseCenter
    float4 p1;      // Capsule: x=radius; Cone: x=baseHalfW; Circle: x=squashY (1.0 normal)
    float4 color;   // Straight base RGB + alpha
    uint   kind;    // 0=ShadedSnowCircle, 1=FlatCircle, 2=Capsule, 3=ConeHat, 4=PuddleEllipse
    uint   flags;   // bit 0: has snow rim/cap highlight
    float2 pad;
};

StructuredBuffer<SdfPrim> g_prims : register(t0);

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
    SdfPrim pr = g_prims[instId];
    float2 minP, maxP;

    if (pr.kind == 0u || pr.kind == 1u || pr.kind == 4u)
    {
        float r = pr.p0.z + 3.0;
        float sy = (pr.kind == 4u) ? pr.p1.x : 1.0;
        minP = pr.p0.xy - float2(r, r * sy + 3.0);
        maxP = pr.p0.xy + float2(r, r * sy + 3.0);
    }
    else if (pr.kind == 2u)
    {
        float r = pr.p1.x + 2.5;
        minP = min(pr.p0.xy, pr.p0.zw) - r;
        maxP = max(pr.p0.xy, pr.p0.zw) + r;
    }
    else // ConeHat
    {
        float hw = pr.p1.x + 4.0;
        minP = min(pr.p0.xy, pr.p0.zw) - float2(hw, 4.0);
        maxP = max(pr.p0.xy, pr.p0.zw) + float2(hw, 4.0);
    }

    float2 dip = lerp(minP, maxP, kQuad[vertId]);
    VSOut o;
    o.pos = float4(
        (dip.x / g_viewportDip.x) * 2.0 - 1.0,
        1.0 - (dip.y / g_viewportDip.y) * 2.0,
        0.0, 1.0);
    o.posDip = dip;
    o.instId = instId;
    return o;
}

float SdCapsule(float2 p, float2 a, float2 b, float r)
{
    float2 pa = p - a, ba = b - a;
    float h = saturate(dot(pa, ba) / max(1e-5, dot(ba, ba)));
    return length(pa - ba * h) - r;
}

float SdIsosceles(float2 p, float2 apex, float2 baseCenter, float halfBase)
{
    float2 axis = baseCenter - apex;
    float h = max(1.0, length(axis));
    float2 dir = axis / h;
    float2 perp = float2(-dir.y, dir.x);
    float2 rel = p - apex;
    float y = dot(rel, dir);
    float x = abs(dot(rel, perp));

    float2 q = float2(x, y);
    float2 a = float2(0.0, 0.0);
    float2 b = float2(halfBase, h);
    float2 e = b - a;
    float2 w = q - a - e * saturate(dot(q - a, e) / dot(e, e));
    float dSide = length(w);
    float dBase = (y > h) ? (y - h) : ( (y < 0.0) ? -y : 1e5 );
    float inside = (y >= 0.0 && y <= h && x <= halfBase * (y / h)) ? -1.0 : 1.0;
    return inside * min(dSide, abs(y - h));
}

float4 PSMain(VSOut input) : SV_TARGET
{
    SdfPrim pr = g_prims[input.instId];
    float2 p = input.posDip;
    float d = 1.0;

    if (pr.kind == 0u || pr.kind == 1u)
    {
        float2 rel = p - pr.p0.xy;
        rel.y /= max(0.35, pr.p1.x);
        d = (length(rel) - pr.p0.z) * min(1.0, pr.p1.x);
    }
    else if (pr.kind == 4u)
    {
        float2 rel = p - pr.p0.xy;
        rel.y /= max(0.15, pr.p1.x);
        d = (length(rel) - pr.p0.z) * pr.p1.x;
    }
    else if (pr.kind == 2u)
    {
        d = SdCapsule(p, pr.p0.xy, pr.p0.zw, pr.p1.x);
    }
    else
    {
        d = SdIsosceles(p, pr.p0.xy, pr.p0.zw, pr.p1.x);
    }

    float aa = saturate(0.5 - d * g_dpiScale) * pr.color.a;
    if (aa <= 0.001)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float3 rgb = pr.color.rgb;
    // Upper-left directional shading + blue shadow on snowballs
    if (pr.kind == 0u)
    {
        float2 n = (p - pr.p0.xy) / max(1.0, pr.p0.z);
        float ndl = dot(n, normalize(float2(-0.65, -0.75)));
        float3 colHi  = float3(0.969, 0.984, 1.000); // #F7FBFF
        float3 colMid = float3(0.890, 0.929, 0.973); // #E3EDF8
        float3 colSh  = float3(0.663, 0.741, 0.839); // #A9BDD6
        rgb = lerp(colMid, colHi, smoothstep(0.1, 0.85, ndl));
        rgb = lerp(rgb, colSh, smoothstep(0.1, -0.85, ndl) * 0.65);

        // Soft rim light on upper-left edge
        float rim = smoothstep(0.65, 0.95, length(n)) * saturate(ndl + 0.3);
        rgb = lerp(rgb, float3(1.0, 1.0, 1.0), rim * 0.35);
    }
    else if (pr.kind == 3u)
    {
        float shade = saturate(0.85 - ((p.x - pr.p0.x) / max(4.0, pr.p1.x)) * 0.25);
        rgb *= shade;
    }

    return Premultiply(rgb, aa);
}
