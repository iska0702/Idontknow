#include "cloud_march.hlsl"

// Clouds are smooth at pixel scale, so they are marched at half resolution and
// filtered by mboit_resolve. Only sky pixels read this target.
float4 PSMain(PSInput input) : SV_Target {
    uint2 size;
    depthTexture.GetDimensions(size.x, size.y);
    int2 corner = int2(input.pos.xy) * 2;
    // March when any pixel whose bilinear footprint reaches this texel is sky.
    float farthest = 0;
    [unroll] for (int y = -1; y <= 2; ++y)
        [unroll] for (int x = -1; x <= 2; ++x)
            farthest = max(farthest, depthTexture.Load(int3(clamp(corner + int2(x, y), 0, int2(size) - 1), 0)));
    [branch] if (farthest < 1.0f) return 0;
    return MarchClouds((float2(corner) + 1.0f) / float2(size), 1.0f, input.pos.xy);
}
