// Astra Volumetric Fog Compute Shader
// Performs light injection and temporal accumulation in a 3D voxel grid

struct PointLightData {
    float3 position;
    float  range;
    float3 color;
    float  intensity;
};

struct SpotLightData {
    float3 position;
    float  range;
    float3 direction;
    float  intensity;
    float3 color;
    float  innerConeCos;
    float  outerConeCos;
    float  falloff;
    float  enabled;
    float  pad;
};

cbuffer SceneConstantBuffer : register(b0)
{
    float4x4 ViewProj;
    float4x4 PrevViewProj;
    float4x4 CleanViewProj;
    float4x4 PrevCleanViewProj;
    float4x4 Model;
    float4x4 SunViewProj;
    float3   CameraPos;
    float    Pad1;
    float3   LightDir;
    float    Pad2;
    float3   LightColor;
    float    Pad3;
    float2   ScreenRes;
    float    tanHalfFov;
    float    screenHeight;
    uint     startIndexLocation;
    int      baseVertexLocation;
    uint     triangleCount;
    uint     indexFormat;
    uint     meshletCount;
    uint     meshletStart;
    uint     albedoIndex;
    uint     normalIndex;
    uint     rmaIndex;
    uint     aoIndex;
    uint     emissiveIndex;
    uint     padIndices;
    float3   matAlbedo;
    float    matRoughness;
    float    matMetallic;
    float    matReflectance;
    float    matEmission;
    float    matIOR;
    float2   uvTiling;
    float    rainWetness;
    float    rainPuddles;
    float    cloudDensity;
    float    cloudTime;
    uint     numPointLights;
    uint     numSpotLights;
    float    padLights1;
    float    padLights2;
    PointLightData pointLights[16];
    SpotLightData  spotLights[16];
    row_major float4x4 previousModel;
    row_major float4x4 spotShadowViewProj[2];
    float4 spotShadowIndices;
    row_major float4x4 pointShadowViewProj[12];
    float4 pointShadowParams;
    float4 KeyLightDir;   // sun by day, moon at night
    float4 KeyLightColor; // a: moonlight
};

Texture2D<float4> g_AstraGIRadiance : register(t0); // Indirect light from Astra GI

RWTexture3D<float4> g_FogVolume : register(u0);
RWTexture3D<float4> g_AccumulationVolume : register(u1);

#include "cloud_common.hlsl"

// Henyey-Greenstein Phase Function
float PhaseHG(float cosTheta, float g)
{
    float g2 = g * g;
    float denom = 1.0 + g2 - 2.0 * g * cosTheta;
    return (1.0 - g2) / (4.0 * 3.14159265 * max(0.001, pow(max(denom, 0.0001), 1.5)));
}

[numthreads(8, 8, 1)]
void InjectLightCS(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    float3 volumeDims = float3(160, 90, 128);
    if (any(dispatchThreadID >= volumeDims)) return;

    float3 uvw = (float3(dispatchThreadID) + 0.5) / volumeDims;
    
    // Convert voxel depth to approximate world position
    float zDist = 0.5 + pow(uvw.z, 2.0) * 100.0;
    float aspect = ScreenRes.x / max(ScreenRes.y, 1.0);
    float3 rayDir = normalize(float3((uvw.x * 2.0 - 1.0) * max(tanHalfFov, 0.1) * aspect, -(uvw.y * 2.0 - 1.0) * max(tanHalfFov, 0.1), 1.0));
    float3 worldPos = CameraPos + rayDir * zDist;

    float lightIntensity = dot(max(LightColor, KeyLightColor.rgb), float3(0.333f, 0.333f, 0.333f));
    if (lightIntensity <= 0.0001f) {
        g_FogVolume[dispatchThreadID] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    // Direct Lighting with Cloud Shadows
    float3 L = normalize(-KeyLightDir.xyz);
    float3 V = normalize(worldPos - CameraPos);
    float cosTheta = dot(L, V);
    
    float phase = PhaseHG(cosTheta, 0.3);
    float cloudShadow = GetCloudShadow(worldPos, KeyLightDir.xyz, cloudTime, cloudDensity);
    float3 directLight = KeyLightColor.rgb * phase * cloudShadow;

    // Height Falloff
    float fogDensity = 0.02;
    float heightFalloff = 0.05;
    float density = fogDensity * exp(-clamp(worldPos.y * heightFalloff, -20.0, 20.0));
    density = clamp(density, 0.0, 1.0);

    float3 ambient = max(LightColor, KeyLightColor.rgb) * float3(0.05f, 0.08f, 0.12f) * 0.3f;
    float3 finalScattering = (directLight + ambient) * density;
    float extinction = density;

    g_FogVolume[dispatchThreadID] = float4(finalScattering, extinction);
}

[numthreads(8, 8, 1)]
void AccumulateFogCS(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    float3 volumeDims = float3(160, 90, 128);
    if (any(dispatchThreadID.xy >= volumeDims.xy)) return;

    float3 accumulatedScattering = 0;
    float accumulatedTransmittance = 1.0;

    for (uint z = 0; z < 128; ++z)
    {
        uint3 id = uint3(dispatchThreadID.xy, z);
        float4 sliceData = g_FogVolume[id];
        
        float3 voxelScattering = sliceData.rgb;
        float voxelExtinction = sliceData.a;
        
        float stepSize = 0.5;
        float transmittance = exp(-clamp(voxelExtinction * stepSize, 0.0, 20.0));
        
        float3 safeScattering = (voxelScattering - voxelScattering * transmittance) / max(voxelExtinction, 0.0001);
        accumulatedScattering += accumulatedTransmittance * safeScattering;
        accumulatedTransmittance *= transmittance;

        g_AccumulationVolume[id] = float4(accumulatedScattering, accumulatedTransmittance);
    }
}
