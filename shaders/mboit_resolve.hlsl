#include "cloud_march.hlsl"

Texture2D<float4> halfClouds : register(t0);

float4 PSMain(PSInput input) : SV_Target {
    float rawDepth = depthTexture.Load(int3(input.pos.xy, 0));
    // Surfaces can end inside the cloud layer: keep their exact per-pixel distance.
    [branch] if (rawDepth < 1.0f) return MarchClouds(input.uv, rawDepth, input.pos.xy);

    uint2 size;
    halfClouds.GetDimensions(size.x, size.y);
    float2 position = input.pos.xy * 0.5f - 0.5f;
    int2 base = int2(floor(position));
    float2 weight = frac(position);
    int2 last = int2(size) - 1;
    float4 top = lerp(halfClouds.Load(int3(clamp(base, 0, last), 0)),
                      halfClouds.Load(int3(clamp(base + int2(1, 0), 0, last), 0)), weight.x);
    float4 bottom = lerp(halfClouds.Load(int3(clamp(base + int2(0, 1), 0, last), 0)),
                         halfClouds.Load(int3(clamp(base + int2(1, 1), 0, last), 0)), weight.x);
    float4 clouds = lerp(top, bottom, weight.y);

    float3 rayDir = ViewRay(input.uv);
    float3 disks = SunDisk(rayDir, lightDir, sunDiskColor.rgb, saturate((cloudDensity - 0.85f) / 1.60f))
        + MoonDisk(rayDir, lightDir, celestial.y);
    [branch] if (any(disks > 0)) {
        // The discs are far brighter than the sky: only real gaps and thin edges let them through.
        float gap = 1.0f - MarchClouds(input.uv, 1.0f, input.pos.xy, false).a;
        clouds.rgb += disks * 1.5f * gap * sqrt(gap); // 1.5: sky exposure in skybox.hlsl
    }
    // Around the sun its light bursts through thin edges and gaps.
    float3 sun = normalize(-lightDir);
    float burst = exp(-length(rayDir - sun) / 0.07f) * (1.0f - NightMoonVisibility(lightDir)) * saturate(sun.y * 5.0f + 0.1f);
    clouds.rgb += sunDiskColor.rgb * burst * 14.0f * clouds.a * (1.0f - clouds.a) * (1.0f - clouds.a);
    return clouds;
}
