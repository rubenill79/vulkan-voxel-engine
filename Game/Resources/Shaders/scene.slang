// The scene as the camera sees it: lit, textured, shadowed geometry. Used by the opaque and the translucent
// pipelines (the translucent one only differs in how the result is blended).
#include "common.slang"

// Set 0 binding 1: the sun's shadow map, compared against.
[[vk::binding(1, 0)]] Sampler2DShadow shadowMap;

// Set 1: per-material texture array (a plain texture is an array with one layer).
[[vk::binding(0, 1)]] Sampler2DArray albedo;

struct VSOutput
{
    float4 pos : SV_Position;
    float3 fragAmbient;   // ambient light on the surface, times its color
    float3 fragSun;       // the sun's diffuse light on the surface, times its color, before shadows
    float2 fragTexCoord;
    nointerpolation uint fragTextureLayer;
    float3 fragShadowCoord; // xy: texture coordinates in the shadow map, z: depth in it
    float fragFog;          // 0 up close, 1 where the terrain has faded into the sky
};

[shader("vertex")]
VSOutput vertMain(VSInput input)
{
    float4 world = modelToWorld(float3(input.inPosition.xyz), input.inModelColumn0, input.inModelColumn1,
                                input.inModelColumn2, input.inModelColumn3);

    // Unpack the vertex: the color was stored as its square root, the texture coordinates as two 7-bit numbers in
    // eighths of a tile, the layer as a byte.
    float3 color = input.inColorLayer.rgb * input.inColorLayer.rgb;
    uint layer = uint(input.inColorLayer.a * 255.0 + 0.5);
    float2 texCoord = float2(input.inPosition.w & 127, (input.inPosition.w >> 7) & 127) * 0.125;

    // Lighting: ambient plus the sun's diffuse light, both dimmed by the baked occlusion. The normal is rotated
    // by the model matrix (fine for the rotations and translations used here). A surface without a normal is
    // unlit: it gets only its own color.
    float3 ambient = color;
    float3 sun = float3(0.0, 0.0, 0.0);
    float3 shadowPosition = world.xyz;
    float3 normal = input.inLighting.xyz;
    if (dot(normal, normal) > 0.01)
    {
        float3 worldNormal = normalize(input.inModelColumn0.xyz * normal.x + input.inModelColumn1.xyz * normal.y +
                                       input.inModelColumn2.xyz * normal.z);
        float diffuse = max(dot(worldNormal, globals.sunDirection.xyz), 0.0);
        ambient = color * globals.ambientColor.rgb * input.inLighting.w;
        // The clouds between the surface and the sun take their share of its light (their shadows). A surface turned
        // away from the sun gets none of it anyway, so there is nothing to work out for it.
        float clouds = diffuse > 0.0 ? cloudSunTransmittance(world.xyz, globals.sunDirection.xyz) : 1.0;
        sun = color * globals.sunColor.rgb * (diffuse * input.inLighting.w * clouds);
        // Moving the point a little out of the surface before looking it up keeps it from shadowing itself.
        shadowPosition += worldNormal * globals.shadowParams.x;
    }

    float4 shadowClip = mul(globals.sunViewProj, float4(shadowPosition, 1.0));

    VSOutput output;
    output.pos = mul(globals.proj, mul(globals.view, world));
    output.fragAmbient = ambient;
    output.fragSun = sun;
    output.fragTexCoord = texCoord;
    output.fragTextureLayer = layer;
    output.fragShadowCoord = float3(shadowClip.xy * 0.5 + 0.5, shadowClip.z - globals.shadowParams.z);

    // Far terrain fades into the sky towards its edge, so that it never shows as a cut-off line. It depends on how far
    // the point is from the fog's center on the ground, not on how far from the camera it is.
    float fadeSpan = max(globals.fogParams.w - globals.fogParams.z, 1.0);
    float fade = saturate((distance(world.xy, globals.fogParams.xy) - globals.fogParams.z) / fadeSpan);
    output.fragFog = fade * fade * (3.0 - 2.0 * fade);
    return output;
}

// How much of the sun reaches a point, from 0 (in shadow) to 1: the average of a 3x3 block of shadow map
// comparisons, each of which the hardware already averages over four texels.
float sunVisibility(float3 shadowCoord)
{
    if (globals.shadowParams.w < 0.5)
    {
        return 1.0;
    }
    // Outside the shadow map nothing is known, and nothing is shadowed: terrain far away, past where the map reaches,
    // is lit. (The margin keeps the blur below from reading past the edge.)
    float texel = globals.shadowParams.y;
    float margin = 2.0 * texel;
    if (shadowCoord.x < margin || shadowCoord.y < margin || shadowCoord.x > 1.0 - margin ||
        shadowCoord.y > 1.0 - margin || shadowCoord.z < 0.0 || shadowCoord.z > 1.0)
    {
        return 1.0;
    }
    float visibility = 0.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            visibility += shadowMap.SampleCmp(shadowCoord.xy + float2(x, y) * texel, shadowCoord.z);
        }
    }
    return visibility / 9.0;
}

[shader("fragment")]
float4 fragMain(VSOutput vertIn) : SV_TARGET
{
    float3 texCoord = float3(vertIn.fragTexCoord, float(vertIn.fragTextureLayer));
    float3 light = vertIn.fragAmbient + vertIn.fragSun * sunVisibility(vertIn.fragShadowCoord);
    float4 color = albedo.Sample(texCoord) * float4(light, 1.0);
    color.rgb = lerp(color.rgb, globals.fogColor.rgb, vertIn.fragFog);
    return color;
}
