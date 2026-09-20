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
};

[shader("vertex")]
VSOutput vertMain(VSInput input)
{
    float4 world = modelToWorld(input.inPosition, input.inModelColumn0, input.inModelColumn1, input.inModelColumn2,
                                input.inModelColumn3);

    // Lighting: ambient plus the sun's diffuse light, both dimmed by the baked occlusion. The normal is rotated
    // by the model matrix (fine for the rotations and translations used here). A surface without a normal is
    // unlit: it gets only its own color.
    float3 ambient = input.inColor;
    float3 sun = float3(0.0, 0.0, 0.0);
    float3 shadowPosition = world.xyz;
    float3 normal = input.inLighting.xyz;
    if (dot(normal, normal) > 0.01)
    {
        float3 worldNormal = normalize(input.inModelColumn0.xyz * normal.x + input.inModelColumn1.xyz * normal.y +
                                       input.inModelColumn2.xyz * normal.z);
        float diffuse = max(dot(worldNormal, globals.sunDirection.xyz), 0.0);
        ambient = input.inColor * globals.ambientColor.rgb * input.inLighting.w;
        sun = input.inColor * globals.sunColor.rgb * (diffuse * input.inLighting.w);
        // Moving the point a little out of the surface before looking it up keeps it from shadowing itself.
        shadowPosition += worldNormal * globals.shadowParams.x;
    }

    float4 shadowClip = mul(globals.sunViewProj, float4(shadowPosition, 1.0));

    VSOutput output;
    output.pos = mul(globals.proj, mul(globals.view, world));
    output.fragAmbient = ambient;
    output.fragSun = sun;
    output.fragTexCoord = input.inTexCoord;
    output.fragTextureLayer = input.inTextureLayer;
    output.fragShadowCoord = float3(shadowClip.xy * 0.5 + 0.5, shadowClip.z - globals.shadowParams.z);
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
    float texel = globals.shadowParams.y;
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
    return albedo.Sample(texCoord) * float4(light, 1.0);
}
