struct VSInput
{
    // Vertex binding 0: the mesh's vertices.
    float3 inPosition;
    float3 inColor;
    float2 inTexCoord;
    uint inTextureLayer;
    // Surface normal (xyz) and ambient occlusion (w, 1 = fully lit). A zero normal means "unlit".
    float4 inLighting;
    // Vertex binding 1, advancing once per draw: the columns of the draw's model matrix.
    float4 inModelColumn0;
    float4 inModelColumn1;
    float4 inModelColumn2;
    float4 inModelColumn3;
};

// Set 0: per-frame globals, shared by every draw in the frame.
struct GlobalUniforms
{
    float4x4 view;
    float4x4 proj;
    float4 sunDirection;  // xyz: unit vector from the scene toward the sun
    float4 sunColor;      // rgb: linear color with the intensity multiplied in
    float4 ambientColor;  // rgb
    float4x4 sunViewProj; // world space to the shadow map's clip space
    // x: how far to push a surface along its normal before the shadow lookup (world units)
    // y: the size of a shadow map texel in texture coordinates
    // z: depth bias, in the shadow map's 0..1 depth units
    // w: 1 if the sun casts shadows
    float4 shadowParams;
};
[[vk::binding(0, 0)]] ConstantBuffer<GlobalUniforms> globals;
[[vk::binding(1, 0)]] Sampler2DShadow shadowMap;

// Set 1: per-material texture array (a plain texture is an array with one layer).
[[vk::binding(0, 1)]] Sampler2DArray albedo;

// model * (position, 1), written out column by column so it doesn't depend on matrix layout rules.
float4 toWorld(VSInput input)
{
    float3 p = input.inPosition;
    return input.inModelColumn0 * p.x + input.inModelColumn1 * p.y + input.inModelColumn2 * p.z +
           input.inModelColumn3;
}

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
    float4 world = toWorld(input);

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

// Renders the scene from the sun's point of view into the shadow map: only depth is written.
struct ShadowVSOutput
{
    float4 pos : SV_Position;
};

[shader("vertex")]
ShadowVSOutput shadowVertMain(VSInput input)
{
    ShadowVSOutput output;
    output.pos = mul(globals.sunViewProj, toWorld(input));
    return output;
}

// Debug lines: unlit, one color per vertex.
struct LineVSInput
{
    float3 inPosition;
    float3 inColor;
};

struct LineVSOutput
{
    float4 pos : SV_Position;
    float3 color;
};

[shader("vertex")]
LineVSOutput lineVertMain(LineVSInput input)
{
    float4 clip = mul(globals.proj, mul(globals.view, float4(input.inPosition, 1.0)));
    // Pull the line a hair toward the camera, so a line along the edge of a block isn't broken up by the
    // faces it lies in.
    clip.z -= clip.w * 2e-6;

    LineVSOutput output;
    output.pos = clip;
    output.color = input.inColor;
    return output;
}

[shader("fragment")]
float4 lineFragMain(LineVSOutput vertIn) : SV_TARGET
{
    return float4(vertIn.color, 1.0);
}
