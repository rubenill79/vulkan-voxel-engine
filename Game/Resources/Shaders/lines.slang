// Debug lines: unlit, one color per vertex, in world space (see Renderer::addDebugLine).
#include "common.slang"

struct LineVSInput
{
    [[vk::location(0)]] float3 inPosition;
    [[vk::location(1)]] float3 inColor;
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
