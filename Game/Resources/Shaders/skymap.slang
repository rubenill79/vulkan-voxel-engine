// Bakes the sky into two small cube maps, once a frame, for the surfaces that mirror it and are lit by it (see SkyMap in the C++ code):
//  - the sky cube: level 0 is the sky and the ground as they are, the levels after it the same, blurred as the shine of a rougher surface blurs what it mirrors
//    (the GGX lobe, found with a fixed set of samples), the last being all of it together. A surface reads one level of it with one fetch (skyEnvironment()).
//  - the irradiance cube: how much light a surface facing each direction gets from the sky and the ground, as a share of what a surface facing every direction at
//    once would get (skyAmbient() multiplies it with the ambient color, so the mood of the day and night stays in the lighting controller's hands, and the surface
//    gets the sky's blue from above and the horizon's warmth at sunset from the side).
// All of it comes from the sky's formulas, which cost a dozen powers and exponentials each; the few thousand texels here pay that once instead of the world's pixels.
// Two compute passes: skyBakeMain does the first level, a thread for each texel; skyFilterMain does every texel of the other levels and of the irradiance cube, a group of
// FILTER_SAMPLES threads for each (one sample of the sky for each thread, added up in the group: the sums are hundreds of evaluations, which one thread would do one after
// the other, a long wait for the whole pass).
#include "common.slang"

[[vk::binding(0, 1)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> skyLevel0;
[[vk::binding(1, 1)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> skyLevel1;
[[vk::binding(2, 1)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> skyLevel2;
[[vk::binding(3, 1)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> skyLevel3;
[[vk::binding(4, 1)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> skyLevel4;
[[vk::binding(5, 1)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> irradianceOut;

// The samples of a texel: the size of the group, which must match SkyMap.cpp (its dispatch is one group for each texel of the filtered levels and of the irradiance cube).
static const int FILTER_SAMPLES = 64;

// The direction a place on a face of a cube map stands for: `st` goes from 0 to 1 along the rows and columns of the face's picture (the face selection of the Vulkan
// spec, run backwards).
float3 cubeDirection(uint face, float2 st)
{
    float sc = st.x * 2.0 - 1.0;
    float tc = st.y * 2.0 - 1.0;
    float3 d;
    if (face == 0u)
    {
        d = float3(1.0, -tc, -sc);
    }
    else if (face == 1u)
    {
        d = float3(-1.0, -tc, sc);
    }
    else if (face == 2u)
    {
        d = float3(sc, 1.0, tc);
    }
    else if (face == 3u)
    {
        d = float3(sc, -1.0, -tc);
    }
    else if (face == 4u)
    {
        d = float3(sc, -tc, 1.0);
    }
    else
    {
        d = float3(-sc, -tc, -1.0);
    }
    return normalize(d);
}

// The radical inverse of an integer in base 2 (the second coordinate of a Hammersley point).
float radicalInverse(uint bits)
{
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}

// A frame (tangent, bitangent) round a direction.
void frameAround(float3 n, out float3 t, out float3 b)
{
    float3 up = abs(n.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

// One of the samples that make the sky as a surface of roughness `roughness` mirrors it when it looks straight at `n`: the average of the sky over the lobe of the GGX
// shine, found with samples that follow the lobe (so that each counts for the same), each weighted by how much it leans toward the surface. rgb is the sample's color
// times its weight, a the weight.
float4 prefilterSample(float3 n, float3 t, float3 b, float roughness, int i)
{
    float alpha = roughness * roughness;
    float u1 = (float(i) + 0.5) / float(FILTER_SAMPLES);
    float u2 = radicalInverse(uint(i));
    float cosTheta = sqrt((1.0 - u1) / (1.0 + (alpha * alpha - 1.0) * u1));
    float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
    float phi = 6.2831853 * u2;
    float3 h = t * (sinTheta * cos(phi)) + b * (sinTheta * sin(phi)) + n * cosTheta;
    float3 l = 2.0 * dot(n, h) * h - n; // (the view is the normal: the usual simplification)
    float nl = dot(n, l);
    if (nl <= 0.0)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    return float4(skyRadianceWith(l, true) * nl, nl);
}

// One of the samples of how much light a surface facing `n` gets from the sky and the ground: a cosine-weighted direction over the hemisphere (the color there), and
// one of the evenly spread ones over the whole sphere (the same for every texel: the average of the sky in all directions). Without the sun's glow: the sun is lit as a
// light of its own.
float3 irradianceSample(float3 n, float3 t, float3 b, int i)
{
    float u1 = (float(i) + 0.5) / float(FILTER_SAMPLES);
    float u2 = radicalInverse(uint(i));
    float radius = sqrt(u1);
    float phi = 6.2831853 * u2;
    float3 l = t * (radius * cos(phi)) + b * (radius * sin(phi)) + n * sqrt(max(1.0 - u1, 0.0));
    return skyRadianceWith(l, false);
}

float3 sphereSample(int i)
{
    float z = 1.0 - 2.0 * (float(i) + 0.5) / float(FILTER_SAMPLES);
    float ring = sqrt(max(1.0 - z * z, 0.0));
    float phi = 2.39996323 * float(i);
    return skyRadianceWith(float3(ring * cos(phi), ring * sin(phi), z), false);
}

// The share of light from the two sums: the hemisphere's over the sphere's. A little is added to both so that a color that is almost dark does not make the share wild.
// Half of how much the color of the share differs from gray is kept: the sky's blue from above and its warmth at sunset show, without the whole world taking the sky's
// tint.
float3 irradianceShare(float3 hemisphere, float3 sphere)
{
    float3 share = (hemisphere + 0.004) / (sphere + 0.004);
    float3 weights = float3(0.2126, 0.7152, 0.0722);
    float gray = dot(hemisphere + 0.004, weights) / dot(sphere + 0.004, weights);
    return min(lerp(float3(gray, gray, gray), share, 0.5), float3(3.0, 3.0, 3.0));
}

void writeLevel(int level, uint3 texel, float3 color)
{
    float4 value = float4(color, 1.0);
    if (level == 0)
    {
        skyLevel0[texel] = value;
    }
    else if (level == 1)
    {
        skyLevel1[texel] = value;
    }
    else if (level == 2)
    {
        skyLevel2[texel] = value;
    }
    else if (level == 3)
    {
        skyLevel3[texel] = value;
    }
    else
    {
        skyLevel4[texel] = value;
    }
}

// The first level: the sky and the ground as they are.
[shader("compute")]
[numthreads(8, 8, 1)]
void skyBakeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uint(SKY_CUBE_SIZE) || id.y >= uint(SKY_CUBE_SIZE))
    {
        return;
    }
    float3 direction = cubeDirection(id.z, (float2(id.xy) + 0.5) / float(SKY_CUBE_SIZE));
    writeLevel(0, uint3(id.xy, id.z), skyRadianceWith(direction, true));
}

groupshared float4 sumA[FILTER_SAMPLES];
groupshared float4 sumB[FILTER_SAMPLES];

// The other levels of the sky cube and the irradiance cube: a group for each texel, the levels one after the other (level 1 first, all its faces, then level 2 ...) and the
// irradiance cube last.
[shader("compute")]
[numthreads(64, 1, 1)]
void skyFilterMain(uint3 groupId : SV_GroupID, uint lane : SV_GroupIndex)
{
    // Which texel this group is for.
    uint first = 0u;
    int level = -1; // (-1: the irradiance cube)
    uint size = uint(SKY_IRRADIANCE_SIZE);
    for (int candidate = 1; candidate < SKY_CUBE_LEVELS; ++candidate)
    {
        uint candidateSize = uint(SKY_CUBE_SIZE) >> uint(candidate);
        uint count = 6u * candidateSize * candidateSize;
        if (groupId.x < first + count)
        {
            level = candidate;
            size = candidateSize;
            break;
        }
        first += count;
    }
    uint local = groupId.x - first;
    uint face = local / (size * size);
    uint within = local % (size * size);
    uint2 texel = uint2(within % size, within / size);
    float3 n = cubeDirection(face, (float2(texel) + 0.5) / float(size));
    float3 t;
    float3 b;
    frameAround(n, t, b);

    // This thread's sample.
    if (level >= 0)
    {
        sumA[lane] = prefilterSample(n, t, b, float(level) / float(SKY_CUBE_LEVELS - 1), int(lane));
        sumB[lane] = float4(0.0, 0.0, 0.0, 0.0);
    }
    else
    {
        sumA[lane] = float4(irradianceSample(n, t, b, int(lane)), 0.0);
        sumB[lane] = float4(sphereSample(int(lane)), 0.0);
    }
    GroupMemoryBarrierWithGroupSync();
    // Added up in the group.
    for (uint stride = uint(FILTER_SAMPLES) / 2u; stride > 0u; stride >>= 1u)
    {
        if (lane < stride)
        {
            sumA[lane] += sumA[lane + stride];
            sumB[lane] += sumB[lane + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0u)
    {
        if (level >= 0)
        {
            writeLevel(level, uint3(texel, face), sumA[0].rgb / max(sumA[0].a, 1e-4));
        }
        else
        {
            irradianceOut[uint3(texel, face)] = float4(irradianceShare(sumA[0].rgb / float(FILTER_SAMPLES), sumB[0].rgb / float(FILTER_SAMPLES)), 1.0);
        }
    }
}
