// The wireframe debug view: every mesh's triangles drawn as lines, each mesh in a color of its own, so that it shows how
// the world is cut into triangles (what the mesher merged, where a mesh ends and the next begins) and what the GPU is
// given to draw. Like the shadow pass it only reads each vertex's position and the draw's model matrix, so the pipeline's
// vertex input describes just these (see Pipeline.cpp), at the same locations as in common.slang.
#include "common.slang"

struct WireVSInput
{
    [[vk::location(0)]] int4 inPosition; // xyz: the position in the mesh's units (see VSInput)
    [[vk::location(5)]] float4 inModelColumn0;
    [[vk::location(6)]] float4 inModelColumn1;
    [[vk::location(7)]] float4 inModelColumn2;
    [[vk::location(8)]] float4 inModelColumn3;
};

struct WireVSOutput
{
    float4 pos : SV_Position;
    nointerpolation float3 color;
};

[shader("vertex")]
WireVSOutput wireVertMain(WireVSInput input)
{
    float4 world = modelToWorld(float3(input.inPosition.xyz), input.inModelColumn0, input.inModelColumn1, input.inModelColumn2,
                                input.inModelColumn3);

    // Where the draw's origin is picks its color: chunks sit on a grid 16 blocks apart, so neighbours get unrelated
    // colors, and every triangle of one chunk's mesh has the same one.
    float3 origin = input.inModelColumn3.xyz;
    float hue = hash21(origin.xy * 0.0625 + origin.z * float2(2.3125, 5.6875));
    float3 palette = 0.5 + 0.5 * cos(6.2831853 * (hue + float3(0.0, 0.33, 0.67)));

    WireVSOutput output;
    output.pos = mul(globals.proj, mul(globals.view, world));
    output.color = 0.3 + 0.7 * palette;
    return output;
}

[shader("fragment")]
float4 wireFragMain(WireVSOutput input) : SV_TARGET
{
    return float4(input.color, 1.0);
}
