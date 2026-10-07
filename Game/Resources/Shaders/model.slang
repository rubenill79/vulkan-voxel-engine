// Models (glTF files): a metallic-roughness material lit by the sun (through the clouds, and in the shadows of the terrain and of other
// models) and by the sky, which the metal mirrors. The world's block surfaces are lit by scene.slang; this is for what is not made of blocks.
// The vertex input is the model's own (see ModelRenderer.cpp), with the draw's model matrix as in the world's shaders.
#include "common.slang"

// Set 1: the pictures of a material (a plain white or flat one stands in for each that the model does not have), and its factors.
[[vk::binding(0, 1)]] Sampler2DArray baseColorMap;
[[vk::binding(1, 1)]] Sampler2DArray metalRoughMap; // green: roughness, blue: metalness
[[vk::binding(2, 1)]] Sampler2DArray normalMap;
[[vk::binding(3, 1)]] Sampler2DArray occlusionMap; // red: how much light reaches
[[vk::binding(4, 1)]] Sampler2DArray emissiveMap;

struct ModelMaterial
{
    float4 baseColor;
    float4 emissive; // rgb: the glow, a: how strong the normal map is
    float4 params;   // x: metallic, y: roughness, z: occlusion strength, w: the alpha under which a pixel is left out (negative: none)
};
[[vk::binding(5, 1)]] ConstantBuffer<ModelMaterial> material;

struct ModelVSInput
{
    [[vk::location(0)]] float3 inPosition;
    [[vk::location(1)]] float3 inNormal;
    [[vk::location(2)]] float2 inTexCoord;
    [[vk::location(5)]] float4 inModelColumn0;
    [[vk::location(6)]] float4 inModelColumn1;
    [[vk::location(7)]] float4 inModelColumn2;
    [[vk::location(8)]] float4 inModelColumn3;
};

struct ModelVSOutput
{
    float4 pos : SV_Position;
    float3 world;
    float3 normal;
    float2 texCoord;
    float3 shadowCoord; // xy: texture coordinates in the shadow map, z: depth in it
    float clipDistance : SV_ClipDistance; // negative where a reflection cuts the geometry off: under the water's plane
};

[shader("vertex")]
ModelVSOutput modelVertMain(ModelVSInput input)
{
    float4 world = modelToWorld(input.inPosition, input.inModelColumn0, input.inModelColumn1, input.inModelColumn2, input.inModelColumn3);
    // The normal turns with the model (an even scale keeps it a normal after it is made a unit again).
    float3 normal = normalize(input.inModelColumn0.xyz * input.inNormal.x + input.inModelColumn1.xyz * input.inNormal.y +
                              input.inModelColumn2.xyz * input.inNormal.z);

    ModelVSOutput output;
    output.pos = mul(globals.proj, mul(globals.view, world));
    output.world = world.xyz;
    output.normal = normal;
    output.texCoord = input.inTexCoord;
    // Moving the point a little out of the surface before looking it up keeps it from shadowing itself.
    float4 shadowClip = mul(globals.sunViewProj, float4(world.xyz + normal * globals.shadowParams.x, 1.0));
    output.shadowCoord = float3(shadowClip.xy * 0.5 + 0.5, shadowClip.z - globals.shadowParams.z);
    output.clipDistance = globals.mirrorClip.x > 0.5 ? world.z - globals.mirrorClip.y : 1.0;
    return output;
}

// The shadow map: only where each vertex is.
struct ModelShadowInput
{
    [[vk::location(0)]] float3 inPosition;
    [[vk::location(5)]] float4 inModelColumn0;
    [[vk::location(6)]] float4 inModelColumn1;
    [[vk::location(7)]] float4 inModelColumn2;
    [[vk::location(8)]] float4 inModelColumn3;
};

struct ModelShadowOutput
{
    float4 pos : SV_Position;
};

[shader("vertex")]
ModelShadowOutput modelShadowVertMain(ModelShadowInput input)
{
    ModelShadowOutput output;
    output.pos = mul(globals.sunViewProj, modelToWorld(input.inPosition, input.inModelColumn0, input.inModelColumn1, input.inModelColumn2,
                                                       input.inModelColumn3));
    return output;
}

static const float PI = 3.14159265;

// The share of light a surface mirrors, from f0 (head on) to all of it (at a grazing angle).
float3 fresnelSchlick(float3 f0, float cosine)
{
    return f0 + (1.0 - f0) * pow(1.0 - cosine, 5.0);
}

// How many of a rough surface's tiny facets face the half vector (GGX).
float distributionGGX(float NdotH, float a2)
{
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}

// How many of them are hidden from the light or the eye by their neighbours (Smith, height correlated), over 4 N.L N.V.
float visibilitySmith(float NdotL, float NdotV, float a2)
{
    float v = NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2);
    float l = NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2);
    return 0.5 / max(v + l, 1e-5);
}

// What a surface mirrors of the whole sky together, given how rough it is and how head on it is seen (a fit to the integral, Karis).
float3 environmentBrdf(float3 f0, float roughness, float NdotV)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

// What is mirrored in a direction: the sky above the horizon and the ground below it, blurred toward the average light as the surface gets rougher.
float3 environmentAt(float3 dir, float roughness)
{
    float3 sky = skyGradient(normalize(float3(dir.xy, max(dir.z, 0.03))));
    float3 ground = globals.ambientColor.rgb * 0.7;
    float3 color = lerp(ground, sky, smoothstep(-0.2, 0.05, dir.z));
    return lerp(color, globals.ambientColor.rgb, roughness * roughness * 0.85);
}

[shader("fragment")]
float4 modelFragMain(ModelVSOutput vertIn, bool isFront : SV_IsFrontFace) : SV_TARGET
{
    float3 uvw = float3(vertIn.texCoord, 0.0);
    float4 base = baseColorMap.Sample(uvw) * material.baseColor;
    if (material.params.w >= 0.0 && base.a < material.params.w)
    {
        discard;
    }
    float3 numbers = metalRoughMap.Sample(uvw).rgb;
    float metallic = saturate(numbers.b * material.params.x);
    float roughness = clamp(numbers.g * material.params.y, 0.04, 1.0);
    float occlusion = lerp(1.0, occlusionMap.Sample(uvw).r, material.params.z);
    float3 emissive = emissiveMap.Sample(uvw).rgb * material.emissive.rgb;

    // The surface's normal: the model's, seen from the side that faces the eye, bent by the normal map. The map's directions are across
    // the picture (along u) and up it, which the pixel's change of position and of texture coordinates between neighbours give.
    float3 N = normalize(vertIn.normal);
    if (!isFront)
    {
        N = -N;
    }
    float3 position1 = ddx(vertIn.world);
    float3 position2 = ddy(vertIn.world);
    float2 uv1 = ddx(vertIn.texCoord);
    float2 uv2 = ddy(vertIn.texCoord);
    float determinant = uv1.x * uv2.y - uv2.x * uv1.y;
    if (abs(determinant) > 1e-12)
    {
        float3 tangent = (position1 * uv2.y - position2 * uv1.y) / determinant;
        tangent = tangent - N * dot(N, tangent);
        if (dot(tangent, tangent) > 1e-20)
        {
            tangent = normalize(tangent);
            float3 bitangent = cross(N, tangent);
            float3 tangentNormal = normalMap.Sample(uvw).xyz * 2.0 - 1.0;
            tangentNormal.xy *= material.emissive.a;
            N = normalize(tangent * tangentNormal.x + bitangent * tangentNormal.y + N * tangentNormal.z);
        }
    }

    float3 V = normalize(globals.cameraPosition.xyz - vertIn.world);
    float NdotV = max(dot(N, V), 1e-3);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), base.rgb, metallic);
    float3 diffuseColor = base.rgb * (1.0 - metallic);
    float a = roughness * roughness;
    float a2 = a * a;

    // The sky's light, all round: more from above than from below.
    float3 color = diffuseColor * globals.ambientColor.rgb * (occlusion * (0.65 + 0.35 * N.z));
    // And what the sky and the ground look like in the mirror of the surface, more of it the smoother and the more slanted.
    float3 reflected = reflect(-V, N);
    color += environmentAt(reflected, roughness) * environmentBrdf(f0, roughness, NdotV) * occlusion;

    // The sun, where the clouds and the shadows let it through. (Like the world's surfaces, a diffuse surface takes the sun's color
    // as it is; the shine is scaled to match.)
    float3 toSun = globals.sunDirection.xyz;
    float NdotL = saturate(dot(N, toSun));
    float3 sunLight = globals.sunColor.rgb * NdotL;
    if (sunLight.x + sunLight.y + sunLight.z > 0.0)
    {
        float clouds = cloudSunTransmittance(vertIn.world, toSun);
        if (clouds > 0.0)
        {
            sunLight *= clouds * sunVisibility(vertIn.shadowCoord);
            float3 H = normalize(V + toSun);
            float NdotH = saturate(dot(N, H));
            float VdotH = saturate(dot(V, H));
            float3 F = fresnelSchlick(f0, VdotH);
            float specular = distributionGGX(NdotH, a2) * visibilitySmith(NdotL, NdotV, a2);
            color += (diffuseColor + F * (specular * PI)) * sunLight;
        }
    }
    color += emissive;

    // The air between the camera and the surface, and the fading of what is far away into the sky, as for the world's surfaces.
    if (globals.airParams.x > 0.5)
    {
        color = throughAir(color, globals.cameraPosition.xyz, vertIn.world, vertIn.pos.xy, true);
    }
    float fadeSpan = max(globals.fogParams.w - globals.fogParams.z, 1.0);
    float fade = saturate((distance(vertIn.world.xy, globals.fogParams.xy) - globals.fogParams.z) / fadeSpan);
    if (fade > 0.0)
    {
        float3 fogColor = skyGradient(normalize(vertIn.world - globals.cameraPosition.xyz));
        color = lerp(color, fogColor, fade * fade * (3.0 - 2.0 * fade));
    }
    return float4(color, 1.0);
}
