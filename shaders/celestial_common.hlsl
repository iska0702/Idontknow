#ifndef ENGINE_CELESTIAL_COMMON
#define ENGINE_CELESTIAL_COMMON

float NightMoonVisibility(float3 incomingSun) {
    return smoothstep(.015f, .17f, incomingSun.y);
}

float3 MoonDirection(float3 incomingSun) {
    return normalize(float3(incomingSun.x, max(.18f, incomingSun.y), incomingSun.z));
}

// The discs of the sun and moon. With clouds on they are drawn by the cloud resolve
// pass, which knows how much cloud covers them; otherwise by the sky itself.
static const float SunRadius = .036f;  // radians, larger than life
static const float MoonRadius = .033f;

float3 SunDisk(float3 direction, float3 incomingSun, float3 color, float overcast) {
    float3 sun = normalize(-incomingSun);
    float weight = (1.f - NightMoonVisibility(incomingSun)) * saturate(sun.y * 5.f + .1f);
    // The chord keeps precision that acos of a dot product near one loses.
    float disk = 1.f - smoothstep(SunRadius * .90f, SunRadius, length(direction - sun));
    return color * lerp(15.f, 1.8f, overcast) * disk * weight;
}

float3 MoonHalo(float3 direction, float3 incomingSun, float intensity) {
    float visibility = NightMoonVisibility(incomingSun) * intensity;
    if (visibility <= 0 || direction.y <= 0) return 0;
    return float3(.74f,.83f,1.f) * pow(saturate(dot(direction, MoonDirection(incomingSun))), 160.f) * .014f * visibility;
}

float3 MoonDisk(float3 direction, float3 incomingSun, float intensity) {
    float visibility = NightMoonVisibility(incomingSun) * intensity;
    if (visibility <= 0 || direction.y <= 0) return 0;
    float3 moon = MoonDirection(incomingSun);
    float disk = 1.f - smoothstep(MoonRadius * .94f, MoonRadius, length(direction - moon));
    float surface = 1.f;
    if (disk > 0) {
        float3 axis = abs(moon.y) > .98f ? float3(1,0,0) : float3(0,1,0);
        float3 right = normalize(cross(axis, moon));
        float2 uv = float2(dot(direction, right), dot(direction, cross(moon, right))) / MoonRadius;
        // Dark seas: centre and sharpness of each patch, with a wavy outline.
        static const float3 seas[6] = { float3(-.38f,.38f,7), float3(.18f,.48f,14), float3(.42f,.20f,11),
            float3(-.55f,-.08f,6), float3(-.18f,-.42f,13), float3(.72f,.28f,40) };
        float2 p = uv + .06f * sin(uv.yx * 11.f + float2(0, 2));
        float maria = 0;
        [unroll] for (int i = 0; i < 6; ++i) maria += exp(-dot(p - seas[i].xy, p - seas[i].xy) * seas[i].z);
        surface = (1.f - .42f * saturate(maria)) * lerp(.68f, 1.f, sqrt(saturate(1.f - dot(uv,uv))));
    }
    return float3(.74f,.83f,1.f) * (disk * surface * .62f) * visibility;
}

float3 MoonRadiance(float3 direction, float3 incomingSun, float intensity) {
    return MoonDisk(direction, incomingSun, intensity) + MoonHalo(direction, incomingSun, intensity);
}
#endif
