// Shared by the half-resolution cloud pass (mboit_gather) and its full-resolution
// resolve (mboit_resolve). Three layers: cumulus to cumulonimbus below, altocumulus
// in the middle and ice cirrus on top.
#include "cloud_common.hlsl"
#include "celestial_common.hlsl"

struct PSInput {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD;
};

cbuffer CloudConstants : register(b0) {
    float4x4 invViewProj;
    float3 cameraPos;
    float time;
    float3 lightDir;
    float cloudDensity;
    float4 celestial; // sun intensity, moon intensity, lunar radius in radians, cloud distance in metres
    float4 upperLayers; // altocumulus amount, cirrus amount
    float4 sunDiskColor;
};

PSInput VSMain(uint vertexId : SV_VertexID) {
    PSInput output;
    output.uv = float2((vertexId << 1) & 2, vertexId & 2);
    output.pos = float4(output.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return output;
}

Texture2D<float> depthTexture : register(t1);

static const float EarthDiameter = 12742000.0f;
static const float2 MidLayer = float2(3900.0f, 4350.0f);
static const float HighLayer = 8200.0f;

// Height over the curved ground, so distant clouds sink towards the horizon.
float RayAltitude(float3 rayDir, float t) {
    return cameraPos.y + t * (rayDir.y + t * (1.0f - rayDir.y * rayDir.y) / EarthDiameter);
}

// Distance at which the ray reaches an altitude, or -1. far selects the second crossing.
float RayToAltitude(float3 rayDir, float altitude, bool far) {
    float a = (1.0f - rayDir.y * rayDir.y) / EarthDiameter;
    float c = cameraPos.y - altitude;
    float d = rayDir.y * rayDir.y - 4.0f * a * c;
    if (d < 0) return -1;
    float root = sqrt(d);
    // Both forms avoid subtracting nearly equal numbers.
    float q = -0.5f * (rayDir.y + (rayDir.y >= 0 ? root : -root));
    float t0 = abs(q) > 1e-9f ? c / q : -1;
    float t1 = a > 1e-12f ? q / a : -1;
    float nearest = min(t0, t1), farthest = max(t0, t1);
    return far ? farthest : nearest >= 0 ? nearest : farthest;
}

// Part of the ray between two altitudes, nearest stretch only.
bool RayThroughLayer(float3 rayDir, float2 layer, out float entry, out float exit) {
    entry = exit = 0;
    if (cameraPos.y < layer.x) {
        entry = RayToAltitude(rayDir, layer.x, true);
        exit = RayToAltitude(rayDir, layer.y, true);
    } else if (cameraPos.y > layer.y) {
        if (rayDir.y >= 0) return false;
        entry = RayToAltitude(rayDir, layer.y, false);
        exit = RayToAltitude(rayDir, layer.x, false);
        if (exit < 0) exit = entry + 30000.0f;
    } else {
        exit = rayDir.y < 0 ? RayToAltitude(rayDir, layer.x, false) : -1;
        if (exit < 0) exit = RayToAltitude(rayDir, layer.y, true);
    }
    return entry >= 0 && exit > entry;
}

struct CloudLight {
    float3 toLight;
    float3 sun;
    float3 skyTop;    // ambient light reaching the top of a cloud
    float3 skyBottom; // ambient light under the cloud, including light from the ground
    float cosAngle;
};

float HenyeyGreenstein(float cosAngle, float g) {
    float d = max(1.0f + g * g - 2.0f * g * cosAngle, 0.001f);
    return (1.0f - g * g) / (d * sqrt(d));
}

// Light that has scattered once, and weaker, softer light that has scattered repeatedly.
float ScatteredLight(float opticalDepth, float cosAngle) {
    float sum = 0, weight = 1, depth = opticalDepth, g = 1;
    [unroll] for (int i = 0; i < 4; ++i) {
        float phase = lerp(HenyeyGreenstein(cosAngle, 0.72f * g), HenyeyGreenstein(cosAngle, -0.22f * g), 0.42f);
        sum += weight * min(phase, 3.5f) * exp(-depth);
        weight *= 0.55f;
        depth *= 0.24f;
        g *= 0.50f;
    }
    return sum;
}

// Premultiplied light and opacity of the low layer.
float4 MarchLowClouds(float3 rayDir, float entry, float exit, CloudLight light, float dither) {
    float2 layer = CloudLayerBounds(cloudDensity);
    float span = exit - entry;
    int steps = (int)clamp(span / 42.0f, 36.0f, 88.0f);
    // Steps grow with distance: near clouds keep their detail, far ones stay cheap.
    float growth = 1.0f + (0.2f + 2.6f * saturate(span / 15000.0f)) / steps;
    float stepSize = span * (growth - 1.0f) / (pow(growth, steps) - 1.0f);
    float t = entry + stepSize * dither;
    float transmittance = 1;
    float3 radiance = 0;
    bool outside = true;
    float storm = CloudStorm(cloudDensity);

    [loop] for (int i = 0; i < steps && t < exit; ++i, t += stepSize, stepSize *= growth) {
        float3 p = float3(cameraPos.x + rayDir.x * t, RayAltitude(rayDir, t), cameraPos.z + rayDir.z * t);
        float mip = clamp(log2(max(t, 1.0f) / 7000.0f), 0.0f, 3.0f);
        float d = SampleCloudDensity(p, time, cloudDensity, mip);
        [branch] if (d <= 0.004f) { outside = true; continue; }
        [branch] if (outside) {
            // Find where the ray entered the cloud; otherwise steps show up as terraces.
            outside = false;
            float back = min(stepSize, t - entry), lo = t - back, hi = t;
            [unroll] for (int k = 0; k < 3; ++k) {
                float middle = 0.5f * (lo + hi);
                float3 m = float3(cameraPos.x + rayDir.x * middle, RayAltitude(rayDir, middle), cameraPos.z + rayDir.z * middle);
                if (SampleCloudDensity(m, time, cloudDensity, mip) > 0.004f) hi = middle; else lo = middle;
            }
            t = hi + stepSize * 0.25f * dither;
            p = float3(cameraPos.x + rayDir.x * t, RayAltitude(rayDir, t), cameraPos.z + rayDir.z * t);
            d = max(SampleCloudDensity(p, time, cloudDensity, mip), 0.004f);
        }

        float opticalDepth = 0, previous = 0, height;
        float distances[5] = {28, 85, 210, 480, 1050};
        [unroll] for (int j = 0; j < 5; ++j) {
            float s = lerp(previous, distances[j], 0.5f);
            opticalDepth += SampleCloudBody(p + light.toLight * s, time, cloudDensity, mip + 0.5f * j, height) * (distances[j] - previous);
            previous = distances[j];
        }
        opticalDepth *= CloudExtinction;

        float relative = saturate((p.y - layer.x) / 1500.0f);
        // Thick and thin parts of a storm deck let through different amounts of light.
        float folds = CloudNoise(float3(p.x + time * 11.0f, p.y * 2.0f, p.z + time * 5.0f) / 6100.0f, mip).r;
        float deckLight = lerp(1.0f, clamp(2.35f - 2.1f * folds, 0.45f, 1.7f), storm);
        // Thin edges hold little light: their creases look darker than the flanks.
        float powder = lerp(1.0f, 1.0f - exp(-d * 7.0f), 0.45f * saturate(0.6f - 0.4f * light.cosAngle));
        float3 incoming = light.sun * ScatteredLight(opticalDepth, light.cosAngle) * powder
            + deckLight * lerp(light.skyBottom, light.skyTop, relative) * (0.42f + 0.58f * exp(-opticalDepth * 0.10f));

        float through = exp(-d * stepSize * CloudExtinction);
        radiance += incoming * ((1.0f - through) * transmittance);
        transmittance *= through;
        if (transmittance < 0.012f) { transmittance = 0; break; }
    }
    return float4(radiance, 1.0f - transmittance);
}

// Altocumulus: rows of small puffs that thicken into a sheet.
float MidCloudDensity(float3 p, float amount, float mip) {
    float h = (p.y - MidLayer.x) / (MidLayer.y - MidLayer.x);
    if (h <= 0 || h >= 1) return 0;
    float2 xz = p.xz + time * float2(13.0f, -4.0f);
    float patches = CloudNoise(float3(xz / 46000.0f, 0.13f).xzy, 0).a;
    float coverage = saturate((patches - 0.66f + amount * 0.34f) * 3.2f);
    [branch] if (coverage <= 0.01f) return 0;
    float2 bend = CloudNoise(float3(xz / 12000.0f, 0.57f).xzy, mip).ag - 0.5f;
    // Rows run across the wind.
    float2 across = float2(dot(xz, float2(0.83f, 0.56f)), dot(xz, float2(-0.56f, 0.83f))) + bend * 1900.0f;
    float4 puffs = CloudNoise(float3(across.x / 2600.0f, p.y / 2600.0f, across.y / 4700.0f), mip);
    float4 detail = CloudNoise(float3(across.x / 940.0f, p.y / 940.0f, across.y / 1200.0f), mip + 1.0f);
    float shape = puffs.g * 0.78f + detail.b * 0.22f;
    float profile = smoothstep(0.0f, 0.25f, h) * (1.0f - smoothstep(0.45f, 1.0f, h));
    return saturate((shape * lerp(0.72f, 1.0f, profile) - lerp(0.74f, 0.34f, coverage)) * 3.6f) * profile * coverage;
}

float4 MarchMidClouds(float3 rayDir, float entry, float exit, CloudLight light, float dither, float amount) {
    const int steps = 10;
    float stepSize = min(exit - entry, 9000.0f) / steps;
    float t = entry + stepSize * dither;
    float mip = clamp(log2(max(entry, 1.0f) / 8000.0f), 0.0f, 3.0f);
    float transmittance = 1;
    float3 radiance = 0;
    [loop] for (int i = 0; i < steps; ++i, t += stepSize) {
        float3 p = float3(cameraPos.x + rayDir.x * t, RayAltitude(rayDir, t), cameraPos.z + rayDir.z * t);
        float d = MidCloudDensity(p, amount, mip);
        [branch] if (d <= 0.003f) continue;
        float opticalDepth = (MidCloudDensity(p + light.toLight * 70.0f, amount, mip) * 140.0f
            + MidCloudDensity(p + light.toLight * 240.0f, amount, mip) * 200.0f) * 0.012f;
        float h = saturate((p.y - MidLayer.x) / (MidLayer.y - MidLayer.x));
        float3 incoming = light.sun * ScatteredLight(opticalDepth, light.cosAngle) + lerp(light.skyBottom, light.skyTop, 0.35f + 0.65f * h);
        float through = exp(-d * min(stepSize, 260.0f) * 0.012f);
        radiance += incoming * ((1.0f - through) * transmittance);
        transmittance *= through;
    }
    return float4(radiance, 1.0f - transmittance);
}

// Cirrus: one thin sheet of ice combed into long fibres by the wind.
float4 HighClouds(float3 rayDir, float t, CloudLight light, float amount) {
    float2 xz = cameraPos.xz + rayDir.xz * t + time * float2(24.0f, 9.0f);
    float mip = clamp(log2(max(t, 1.0f) / 16000.0f), 0.0f, 3.0f);
    float4 broad = CloudNoise(float3(xz / 88000.0f, 0.21f).xzy, 0);
    float2 bend = float2(CloudNoise(float3(xz / 64000.0f, 0.43f).xzy, 0).a, CloudNoise(float3(xz / 47000.0f, 0.83f).xzy, 0).a) - 0.5f;
    float2 along = float2(dot(xz, float2(0.94f, 0.35f)), dot(xz, float2(-0.35f, 0.94f)));
    along += bend * float2(9000.0f, 5200.0f);
    float fibres = CloudNoise(float3(along.x / 70000.0f, 0.15f, along.y / 15000.0f), mip).a * 0.50f
        + CloudNoise(float3(along.x / 34000.0f, 0.55f, along.y / 6100.0f), mip).a * 0.30f
        + CloudNoise(float3(along.x / 15000.0f, 0.85f, along.y / 2300.0f), mip).a * 0.20f;
    float coverage = saturate((broad.a - 0.70f + amount * 0.45f) * 2.6f);
    float streaks = smoothstep(0.43f, 0.78f, fibres);
    // A faint veil joins the fibres; cirrocumulus ripples appear where it is thickest.
    float ripples = CloudNoise(float3(xz / 5200.0f, 0.33f).xzy, mip).g;
    float depth = coverage * (streaks * 0.70f + 0.02f + saturate(coverage - 0.55f) * saturate(ripples - 0.42f) * 1.1f);
    depth /= max(abs(rayDir.y), 0.22f);
    float opacity = 1.0f - exp(-depth);
    // Ice crystals scatter strongly forward and throw almost no shadow.
    float phase = 0.60f + 0.20f * min(HenyeyGreenstein(light.cosAngle, 0.70f), 3.0f);
    return float4((light.sun * phase + light.skyTop * 0.7f) * opacity, opacity);
}

CloudLight GetCloudLight(float3 rayDir, float altitude) {
    CloudLight light;
    // Higher clouds stay in sunlight after the ground has lost it.
    float sunElevation = -lightDir.y + altitude * 0.0000065f;
    float day = smoothstep(-0.03f, 0.30f, sunElevation);
    float lit = smoothstep(-0.05f, 0.035f, sunElevation);
    float storm = CloudStorm(cloudDensity);

    float3 sunColor = lerp(float3(1.0f, 0.36f, 0.11f), float3(1.0f, 0.95f, 0.88f), smoothstep(0.0f, 0.34f, sunElevation));
    sunColor *= lerp(0.55f, 0.92f, day) * lit * celestial.x;
    float3 skyTop = lerp(float3(0.070f, 0.085f, 0.150f), float3(0.34f, 0.43f, 0.58f), day) * lit;
    float3 skyBottom = lerp(float3(0.045f, 0.045f, 0.075f), float3(0.25f, 0.29f, 0.36f), day) * lit;
    sunColor *= lerp(1.0f, 0.45f, storm);
    skyTop *= lerp(1.0f, 0.55f, storm) * celestial.x;
    skyBottom *= lerp(1.0f, 0.50f, storm) * celestial.x;

    // At sunset only the side of the sky near the sun glows; the opposite side turns to a dim blue dusk.
    float2 view = rayDir.xz / max(length(rayDir.xz), 0.001f);
    float2 solar = -lightDir.xz / max(length(lightDir.xz), 0.001f);
    float dusk = (1.0f - smoothstep(0.08f, 0.36f, sunElevation)) * (1.0f - smoothstep(-0.75f, 0.65f, dot(view, solar)))
        * saturate(length(rayDir.xz) * 1.6f);
    sunColor *= lerp(1.0f, float3(0.40f, 0.52f, 0.80f), dusk);
    skyTop *= lerp(1.0f, float3(0.72f, 0.82f, 1.0f), dusk);
    skyBottom *= lerp(1.0f, float3(0.72f, 0.82f, 1.0f), dusk);

    light.toLight = normalize(-lightDir);
    light.sun = sunColor;
    light.skyTop = skyTop;
    light.skyBottom = skyBottom;
    // Blue light left in the sky after sunset, and starlight.
    float twilight = smoothstep(-0.24f, 0.0f, sunElevation) * (1.0f - day) * (1.0f - 0.6f * lit);
    float3 nightAmbient = float3(0.0014f, 0.0020f, 0.0035f) * (1.0f - lit) + float3(0.085f, 0.100f, 0.160f) * twilight;

    float moonlight = NightMoonVisibility(lightDir) * celestial.y * lerp(1.0f, 0.45f, storm);
    if (moonlight > 0 && lit <= 0) {
        light.toLight = MoonDirection(lightDir);
        // Only clouds around the moon glow, softly; the glow fades out towards the dark rest of the sky.
        float aureole = smoothstep(cos(celestial.z), 1.0f, dot(rayDir, light.toLight));
        light.sun = float3(0.040f, 0.050f, 0.072f) * moonlight * (0.02f + 0.98f * aureole * aureole)
            * (altitude >= MidLayer.x ? 0.45f : 1.0f); // the thin upper clouds stay a veil at night;
        nightAmbient += float3(0.0010f, 0.0014f, 0.0024f) * moonlight * (1.0f + 3.0f * aureole);
    }
    light.skyTop += nightAmbient;
    light.skyBottom += nightAmbient * 0.45f;
    // A low sun lights the clouds from the side; keep the ray from running under the layer.
    light.toLight = normalize(float3(light.toLight.x, max(light.toLight.y, 0.05f), light.toLight.z));
    light.cosAngle = dot(rayDir, light.toLight);
    return light;
}

// Air between the viewer and a far cloud hides it behind the sky colour.
// The haze does not let the sun and moon discs through, so they ask for it to be left out.
float DistanceFade(float t, float range, bool haze) {
    float depth = haze ? t / (range * 0.95f) : 0;
    return exp(-depth * depth) * (1.0f - smoothstep(0.72f, 1.0f, t / range));
}

float3 ViewRay(float2 uv) {
    float4 worldFar = mul(float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 1.0, 1.0), invViewProj);
    return normalize(worldFar.xyz / worldFar.w - cameraPos);
}

// Premultiplied cloud radiance and opacity along one view ray. rawDepth limits
// the ray to the scene surface; pass 1 for sky. ditherPixel offsets the samples.
float4 MarchClouds(float2 uv, float rawDepth, float2 ditherPixel, bool haze = true) {
    if (cloudDensity <= 0.001f) return 0;
    float2 ndc = uv * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float3 rayDir = ViewRay(uv);

    float surface = 1e9f;
    // Sky pixels have no opaque surface to unproject.
    if (rawDepth < 1.0f) {
        float4 world = mul(float4(ndc, rawDepth, 1), invViewProj);
        surface = length(world.xyz / world.w - cameraPos);
    }

    float dither = frac(52.9829189f * frac(dot(ditherPixel, float2(0.06711056f, 0.00583715f))));
    float4 low = 0, mid = 0, high = 0;
    float entry, exit, lowEntry = 1e9f, midEntry = 1e9f, highEntry = 1e9f;

    if (RayThroughLayer(rayDir, CloudLayerBounds(cloudDensity), entry, exit)) {
        lowEntry = entry;
        exit = min(exit, min(celestial.w, surface));
        [branch] if (entry < exit)
            low = MarchLowClouds(rayDir, entry, exit, GetCloudLight(rayDir, 1500.0f), dither)
                * DistanceFade(entry, celestial.w, haze);
    }
    // Upper layers sit behind the low clouds for a viewer on the ground.
    bool behindLow = cameraPos.y < MidLayer.x;
    [branch] if (upperLayers.x > 0.001f && !(behindLow && low.a > 0.985f) && RayThroughLayer(rayDir, MidLayer, entry, exit)) {
        midEntry = entry;
        float range = celestial.w * 1.7f;
        exit = min(exit, min(range, surface));
        [branch] if (entry < exit)
            mid = MarchMidClouds(rayDir, entry, exit, GetCloudLight(rayDir, 4200.0f), dither, upperLayers.x)
                * DistanceFade(entry, range, haze);
    }
    [branch] if (upperLayers.y > 0.001f && !(behindLow && low.a > 0.985f) && (cameraPos.y < HighLayer || rayDir.y < 0)) {
        highEntry = RayToAltitude(rayDir, HighLayer, cameraPos.y < HighLayer);
        float range = celestial.w * 3.0f;
        [branch] if (highEntry > 0 && highEntry < min(range, surface))
            high = HighClouds(rayDir, highEntry, GetCloudLight(rayDir, HighLayer), upperLayers.y)
                * DistanceFade(highEntry, range, haze);
    }

    // Nearest layer in front: bottom up from the ground, top down from above.
    float4 result;
    if (lowEntry <= highEntry) {
        result = low + mid * (1.0f - low.a);
        result += high * (1.0f - result.a);
    } else {
        result = high + mid * (1.0f - high.a);
        result += low * (1.0f - result.a);
    }
    return result;
}
