// Declarations shared by the game's shaders: the vertex layout, the per-frame uniforms and the model transform.
// Each shader #includes this file and still compiles to a SPIR-V module of its own.

// The mesh vertex inputs. The locations must match Vertex and InstanceData in the C++ code.
struct VSInput
{
    // Vertex binding 0: the mesh's vertices, 16 bytes each.
    // xyz: the position in the mesh's own units (the draw's model matrix turns it into blocks); w: the texture
    // coordinates, two 7-bit numbers in eighths of a tile, u in the low bits.
    [[vk::location(0)]] int4 inPosition;
    // rgb: the color, stored as its square root; a: the layer of the material's texture array, out of 255.
    [[vk::location(1)]] float4 inColorLayer;
    // Surface normal (xyz) and ambient occlusion (w, 1 = fully lit). A zero normal means "unlit".
    [[vk::location(4)]] float4 inLighting;
    // Vertex binding 1, advancing once per draw: the columns of the draw's model matrix.
    [[vk::location(5)]] float4 inModelColumn0;
    [[vk::location(6)]] float4 inModelColumn1;
    [[vk::location(7)]] float4 inModelColumn2;
    [[vk::location(8)]] float4 inModelColumn3;
};

// Set 0: per-frame globals, shared by every draw in the frame. Matches GlobalUniforms in Renderer.cpp.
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
    float4 cameraPosition; // xyz: where the camera is
    float4 fogColor;       // rgb: what distant terrain fades into (the sky)
    // xy: the point distances are measured from, z: where the fade starts, w: where it is complete
    float4 fogParams;
    // x: time in seconds, y: coverage (0..1), z: 1 for blocky clouds, w: opacity (0 = no clouds)
    float4 cloudParams;
    // x: height of the lowest layer, y: distance between layers, zw: the wind, in blocks per second
    float4 cloudLayout;
    // x: size of the biggest cloud shapes, yz: the distances from the camera where clouds fade out, w: how much
    // of the sun's light a solid cloud blocks (0 = the clouds cast no shadows)
    float4 cloudMore;
};
[[vk::binding(0, 0)]] ConstantBuffer<GlobalUniforms> globals;

// model * (position, 1), written out column by column so it doesn't depend on matrix layout rules.
float4 modelToWorld(float3 position, float4 column0, float4 column1, float4 column2, float4 column3)
{
    return column0 * position.x + column1 * position.y + column2 * position.z + column3;
}

// ---- The clouds. Their pattern is worked out here, because two shaders need exactly the same one: cloud.slang draws
// them, and scene.slang darkens the ground under them (the shadows). ----

static const int CLOUD_SHEETS = 3;
static const float CLOUD_CELL = 28.0; // how big a square is, in blocky clouds

// A random number from 0 to 1 for each whole-number position.
float hash21(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

// Smooth noise: the four random numbers around a point, blended.
float valueNoise(float2 p)
{
    float2 cell = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(cell);
    float b = hash21(cell + float2(1.0, 0.0));
    float c = hash21(cell + float2(0.0, 1.0));
    float d = hash21(cell + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// Four layers of noise, each twice as fine and half as strong as the one before, from 0 to 1.
float cloudNoise(float2 p)
{
    float sum = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 4; ++i)
    {
        sum += amplitude * valueNoise(p);
        p = p * 2.03 + float2(17.1, 9.2);
        amplitude *= 0.5;
    }
    return sum / 0.9375;
}

// How dense a sheet of cloud is above a place on the ground, before it is cut off at the coverage: each sheet has a
// pattern of its own and drifts a little differently from the others (which gives depth as the camera moves). In
// blocky clouds it is the same all over a square.
float cloudDensityAt(float2 worldXY, float sheet)
{
    float scale = globals.cloudMore.x;
    float2 wind = globals.cloudLayout.zw * (1.0 + 0.3 * sheet);
    float2 sheetOffset = float2(37.2, 11.7) * sheet;
    float2 position = worldXY - wind * globals.cloudParams.x;
    if (globals.cloudParams.z > 0.5)
    {
        position = (floor(position / CLOUD_CELL) + 0.5) * CLOUD_CELL;
    }
    return cloudNoise(position / scale + sheetOffset);
}

// Where the density turns into cloud: more coverage lowers it.
float cloudThreshold()
{
    return lerp(0.70, 0.34, globals.cloudParams.y);
}

// How much cloud there is where the density is this: soft edges, or hard ones in blocky clouds.
float cloudAlphaFromDensity(float density)
{
    float threshold = cloudThreshold();
    if (globals.cloudParams.z > 0.5)
    {
        return density > threshold ? 1.0 : 0.0;
    }
    return smoothstep(threshold, threshold + 0.16, density);
}

// How solid a sheet is (the higher sheets are a little thinner).
float cloudSheetOpacity(float sheet)
{
    return globals.cloudParams.w * (1.0 - 0.2 * sheet);
}

// How much of the sun's light reaches a point through the clouds, from 0 to 1 (1 with no cloud in the way): the
// light comes along a line to the sun, and each sheet above the point takes its share where the line crosses it.
float cloudSunTransmittance(float3 world, float3 towardSun)
{
    float strength = globals.cloudMore.w;
    if (strength <= 0.0 || globals.cloudParams.w <= 0.0 || towardSun.z <= 0.02)
    {
        return 1.0;
    }
    float transmittance = 1.0;
    for (int sheet = 0; sheet < CLOUD_SHEETS; ++sheet)
    {
        float altitude = globals.cloudLayout.x + float(sheet) * globals.cloudLayout.y;
        if (altitude <= world.z)
        {
            continue; // the sheet is not above the point
        }
        float2 crossing = world.xy + towardSun.xy * ((altitude - world.z) / towardSun.z);
        float cloud = cloudAlphaFromDensity(cloudDensityAt(crossing, float(sheet))) * cloudSheetOpacity(float(sheet));
        transmittance *= 1.0 - cloud * strength;
    }
    return transmittance;
}
