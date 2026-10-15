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
    float3 surfaceNormal = N; // (the shadow ray leaves the surface along this one: the normal map's is only for the shading)
    float3 tangent;
    float3 bitangent;
    if (normalMapFrame(vertIn.world, vertIn.texCoord, N, tangent, bitangent))
    {
        float3 tangentNormal = normalMap.Sample(uvw).xyz * 2.0 - 1.0;
        tangentNormal.xy *= material.emissive.a;
        N = normalize(tangent * tangentNormal.x + bitangent * tangentNormal.y + N * tangentNormal.z);
    }

    float3 V = normalize(globals.cameraPosition.xyz - vertIn.world);
    float NdotV = max(dot(N, V), 1e-3);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), base.rgb, metallic);
    float3 diffuseColor = base.rgb * (1.0 - metallic);
    float a = roughness * roughness;
    float a2 = specularAntialiasing(a * a, N);

    // What a surface mirrors of the whole sky together (the split sum): the rest of the light that reaches it is diffuse, so that no more than all of it is given back.
    float3 reflectance = environmentBrdf(f0, roughness, NdotV);
    // The sky's light, all round: the sky's from above, the horizon's from the side, the ground's from below (see skyAmbient()).
    float3 color = diffuseColor * (1.0 - reflectance) * skyAmbient(N) * occlusion;
    // And what the sky and the ground look like in the mirror of the surface, more of it the smoother and the more slanted.
    float3 reflected = reflect(-V, N);
    color += environmentAt(reflected, roughness) * reflectance * occlusion;

    // The lamps' light: scattered by the surface, and thrown back to the eye.
    if (globals.lightParams.x > 0.5)
    {
        float3 lampDiffuse;
        float3 lampSpecular;
        lampLight(vertIn.world, N, surfaceNormal, V, f0, a2, true, lampDiffuse, lampSpecular);
        color += (diffuseColor * (1.0 - reflectance) * lampDiffuse + lampSpecular) * occlusion;
    }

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
#ifdef RAY_TRACING
            sunLight *= clouds * (globals.rayTracingParams.x > 0.5 ? tracedSunVisibility(vertIn.world, surfaceNormal, vertIn.pos.xy)
                                                                   : sunVisibility(vertIn.shadowCoord));
#else
            sunLight *= clouds * sunVisibility(vertIn.shadowCoord);
#endif
            float3 H = normalize(V + toSun);
            float NdotH = saturate(dot(N, H));
            float VdotH = saturate(dot(V, H));
            float3 F = fresnelSchlick(f0, VdotH);
            float specular = distributionGGX(NdotH, a2) * visibilitySmith(NdotL, NdotV, a2);
            // (The share that is mirrored is not also scattered: kD = (1 - F) (1 - metallic), the metallic part being in diffuseColor.)
            color += (diffuseColor * (1.0 - F) + F * (specular * PI)) * sunLight;
        }
    }
    color += emissive * lightGain(1.0); // (a part that glows is a light: brighter than white where the display has room)
    color = softClip(color);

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

// The motion vectors of what moves by itself, for the temporal upscalers (see ModelRenderer::recordMotion()): each copy's unjittered clip positions this frame and
// the last, from matrices the CPU worked out in double (the camera's view and projection times the model's transform), drawn over the camera's own vectors
// (temporal.slang motionFragMain) where the copy is what the scene shows. The picture is the scene's, so the position is moved by the jitter as the scene's is.
struct ModelMotionPush
{
    float2 jitterNdc;
    float2 pad;
};
[[vk::push_constant]] ConstantBuffer<ModelMotionPush> motionParams;

struct ModelMotionInput
{
    [[vk::location(0)]] float3 inPosition;
    [[vk::location(5)]] float4 inCurrentColumn0;
    [[vk::location(6)]] float4 inCurrentColumn1;
    [[vk::location(7)]] float4 inCurrentColumn2;
    [[vk::location(8)]] float4 inCurrentColumn3;
    [[vk::location(9)]] float4 inPreviousColumn0;
    [[vk::location(10)]] float4 inPreviousColumn1;
    [[vk::location(11)]] float4 inPreviousColumn2;
    [[vk::location(12)]] float4 inPreviousColumn3;
};

struct ModelMotionOutput
{
    float4 pos : SV_Position;
    float4 current;
    float4 previous;
};

[shader("vertex")]
ModelMotionOutput modelMotionVertMain(ModelMotionInput input)
{
    float4 p = float4(input.inPosition, 1.0);
    ModelMotionOutput output;
    output.current = input.inCurrentColumn0 * p.x + input.inCurrentColumn1 * p.y + input.inCurrentColumn2 * p.z + input.inCurrentColumn3;
    output.previous = input.inPreviousColumn0 * p.x + input.inPreviousColumn1 * p.y + input.inPreviousColumn2 * p.z + input.inPreviousColumn3;
    output.pos = output.current;
    output.pos.xy += motionParams.jitterNdc * output.current.w;
    return output;
}

[shader("fragment")]
float2 modelMotionFragMain(ModelMotionOutput input) : SV_TARGET
{
    // (Behind the camera in the last frame: no vector worth anything; the camera's own is left to the history's rejection.)
    if (input.previous.w < 1e-4)
    {
        return float2(0.0, 0.0);
    }
    float2 currentNdc = input.current.xy / input.current.w;
    float2 previousNdc = input.previous.xy / input.previous.w;
    // (The picture's rows go down while clip y goes up: as in temporal.slang.)
    float2 currentUv = float2(currentNdc.x * 0.5 + 0.5, 0.5 - currentNdc.y * 0.5);
    float2 previousUv = float2(previousNdc.x * 0.5 + 0.5, 0.5 - previousNdc.y * 0.5);
    return previousUv - currentUv;
}
