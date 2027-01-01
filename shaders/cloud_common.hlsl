#ifndef ENGINE_CLOUD_COMMON
#define ENGINE_CLOUD_COMMON

// Tileable noise from src/Renderer/CloudNoise.h: R billowy masses, G medium cells,
// B fine cells, A smooth gradient noise.
#ifdef CLOUD_STANDALONE
Texture3D<float4> CloudNoiseTexture : register(t15);
SamplerState CloudNoiseSampler : register(s15);
#else
Texture3D<float4> CloudNoiseTexture : register(t0, space9);
SamplerState CloudNoiseSampler : register(s0, space9);
#endif

float4 CloudNoise(float3 p, float mip) {
    return CloudNoiseTexture.SampleLevel(CloudNoiseSampler, p, mip);
}

float CloudStorm(float density) {
    return saturate((density - 0.85f) / 1.80f);
}

// Base and highest possible top of the low cumulus layer, in metres.
float2 CloudLayerBounds(float density) {
    float storm = CloudStorm(density);
    return float2(lerp(950.0f, 620.0f, storm), lerp(2850.0f, 3400.0f, storm));
}

// Shared by visible clouds and surface lighting: same shape, wind and extinction.
static const float CloudExtinction = 0.030f;

float2 CloudWind(float time, float density) {
    return time * lerp(float2(5.0f, 2.0f), float2(11.0f, 5.0f), CloudStorm(density));
}

// Regional weather, x: how much of the sky is covered, y: how tall clouds grow.
float2 CloudWeather(float2 xz, float density) {
    float4 broad = CloudNoise(float3(xz / 31000.0f, 0.37f).xzy, 0);
    float4 local = CloudNoise(float3(xz / 9700.0f, 0.71f).xzy, 0);
    float coverage = lerp(0.24f, 0.60f, saturate(density / 1.5f)) + 0.45f * smoothstep(1.2f, 2.3f, density);
    coverage += (broad.a - 0.5f) * 1.0f + (local.a - 0.5f) * 0.60f;
    float growth = saturate((local.g - 0.35f) * 1.9f + (broad.a - 0.5f) * 0.9f + CloudStorm(density) * 0.35f);
    return float2(saturate(coverage), growth);
}

// Cloud masses without fine detail; cheap enough for light and shadow rays.
// height returns 0 at the cloud base and 1 at the top of this particular cloud.
float SampleCloudBody(float3 p, float time, float density, float mip, out float height) {
    float2 layer = CloudLayerBounds(density);
    height = 0;
    float h = (p.y - layer.x) / (layer.y - layer.x);
    if (h <= 0 || h >= 1 || density <= 0) return 0;
    float2 xz = p.xz + CloudWind(time, density);
    float2 weather = CloudWeather(xz, density);
    [branch] if (weather.x <= 0.02f) return 0;

    // Bases are level in fair weather and sag in heavy, uneven folds in a storm.
    float storm = CloudStorm(density);
    h -= storm * 0.13f * CloudNoise(float3(xz / 5200.0f, 0.19f).xzy, mip).g;
    if (h <= 0) return 0;

    // Flat humilis, rounded mediocris and tall congestus differ in their top.
    float top = lerp(0.22f, 1.0f, weather.y * weather.y);
    height = h / top;
    if (height >= 1) return 0;
    float profile = smoothstep(0.0f, 0.07f, height) * (1.0f - smoothstep(0.35f, 1.0f, height));

    // Wind shear leans tall clouds; the slow bend breaks the regular grid of cells.
    float3 q = float3(xz.x - h * 620.0f, p.y, xz.y - h * 260.0f);
    float2 bend = CloudNoise(q / 7300.0f, mip).ag - 0.5f;
    q.xz += bend * 900.0f;
    float mass = CloudNoise(q / float3(4300.0f, 3600.0f, 4300.0f), mip).r;
    mass += (CloudNoise(q / 1750.0f + 0.31f, mip).g - 0.5f) * 0.30f;

    float threshold = 1.0f - weather.x * 0.78f;
    float body = saturate((mass * profile - threshold * lerp(0.80f, 0.98f, height)) / 0.30f);
    // A storm deck closes its gaps but keeps darker, heavier cells.
    float deck = smoothstep(1.35f, 2.35f, density) * profile * saturate(mass * 1.9f - 0.55f);
    return max(body, deck) * lerp(0.75f, 1.15f, saturate(density * 0.5f));
}

float SampleCloudDensity(float3 p, float time, float density, float mip) {
    float height;
    float body = SampleCloudBody(p, time, density, mip, height);
    [branch] if (body <= 0.001f) return 0;
    // Cauliflower bumps on the flanks and tops, torn wisps under the base.
    float3 q = float3(p.xz + CloudWind(time, density) * 1.15f, p.y - time * 1.5f).xzy;
    float4 coarse = CloudNoise(q / 1900.0f, mip);
    float4 fine = CloudNoise(q / 530.0f + 0.5f, mip + 0.5f);
    float cells = coarse.g * 0.30f + coarse.b * 0.38f + fine.b * 0.32f;
    float erosion = lerp(cells, 1.0f - cells, saturate(height * 7.0f));
    return saturate((body - erosion * 0.95f * (1.0f - body * 0.60f)) / 0.40f);
}

float GetCloudShadow(float3 worldPos, float3 lightDir, float time, float density) {
    if (density <= 0.001f || lightDir.y >= -0.01f) return 1.0f;
    float3 sunRay = normalize(-lightDir);
    float2 layer = CloudLayerBounds(density);
    float entry = max((layer.x - worldPos.y) / sunRay.y, 0.0f);
    float exit = max((layer.y - worldPos.y) / sunRay.y, 0.0f);
    if (exit <= entry) return 1.0f;
    const int steps = 8;
    float stepSize = (exit - entry) / steps;
    float opticalDepth = 0.0f;
    [unroll] for (int i = 0; i < steps; ++i) {
        float height;
        float3 p = worldPos + sunRay * (entry + (i + 0.5f) * stepSize);
        opticalDepth += SampleCloudBody(p, time, density, 2.0f, height);
    }
    // Light also scatters forward through a cloud, so its shadow is never black.
    return lerp(0.10f, 1.0f, exp(-opticalDepth * stepSize * CloudExtinction * 0.35f));
}
#endif
