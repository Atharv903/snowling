#ifndef SNOWLING_COMMON_HLSLI
#define SNOWLING_COMMON_HLSLI

cbuffer FrameCB : register(b0)
{
    float2 g_viewportDip;     // Monitor size in DIPs
    float  g_dpiScale;        // dpi / 96.0
    float  g_time;            // Wrapped simulation time (seconds)

    float2 g_windOffsetDip;   // Accumulated wind integral in DIPs
    float2 g_cursorDip;       // Cursor position in monitor-local DIPs

    float2 g_cursorVelDip;    // Cursor velocity (DIP/s)
    float  g_windStrength;    // Current wind speed (DIP/s)
    float  g_swirlEnabled;    // 1.0 if cursor swirl enabled, else 0.0

    float  g_gustFactor;      // 0..1 gust intensity
    float  g_intensityScale;  // 0.4 / 1.0 / 2.2
    float  g_screenFrost;     // 0..1 non-linear screen-edge frost growth
    float  g_pad0;

    float  g_qualityLevel;    // 0=Low, 1=Med, 2=High
    float  g_frostDebugMode;  // 0=Normal, 1=Height, 2=Normals, 3=Arrival, 4=WipeMask
    float  g_frostFade;       // 0..1 fade-in once async frost assets are ready
    float  g_pad1;
};

// Premultiply RGB by alpha
float4 Premultiply(float3 rgb, float alpha)
{
    return float4(rgb * alpha, alpha);
}

// Fast 1D/2D hashes for procedural shaders
float Hash11(float p)
{
    p = frac(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return frac(p);
}

float Hash21(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

#endif // SNOWLING_COMMON_HLSLI
