// Renders the scene from the sun's point of view into the shadow map: only depth is written, so there is only a
// vertex shader, and it only reads each vertex's position and the draw's model matrix. The shadow pipeline's
// vertex input describes just these (see Pipeline.cpp), at the same locations as in common.slang.
#include "common.slang"

struct ShadowVSInput
{
    [[vk::location(0)]] int4 inPosition; // xyz: the position in the mesh's units (see VSInput)
    [[vk::location(5)]] float4 inModelColumn0;
    [[vk::location(6)]] float4 inModelColumn1;
    [[vk::location(7)]] float4 inModelColumn2;
    [[vk::location(8)]] float4 inModelColumn3;
};

struct ShadowVSOutput
{
    float4 pos : SV_Position;
};

[shader("vertex")]
ShadowVSOutput shadowVertMain(ShadowVSInput input)
{
    ShadowVSOutput output;
    output.pos = mul(globals.sunViewProj, modelToWorld(float3(input.inPosition.xyz), input.inModelColumn0, input.inModelColumn1,
                                                       input.inModelColumn2, input.inModelColumn3));
    return output;
}
