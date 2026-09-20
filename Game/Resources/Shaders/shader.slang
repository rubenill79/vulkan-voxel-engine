struct VSInput
{
    float3 inPosition;
    float3 inColor;
    float2 inTexCoord;
    uint inTextureLayer;
};

// Set 0: per-frame globals, shared by every draw in the frame.
struct GlobalUniforms
{
    float4x4 view;
    float4x4 proj;
};
[[vk::binding(0, 0)]] ConstantBuffer<GlobalUniforms> globals;

// Per-draw data, pushed right before each draw call.
struct PushConstants
{
    float4x4 model;
};
[[vk::push_constant]] ConstantBuffer<PushConstants> push;

// Set 1: per-material texture array (a plain texture is an array with one layer).
[[vk::binding(0, 1)]] Sampler2DArray albedo;

struct VSOutput
{
    float4 pos : SV_Position;
    float3 fragColor;
    float2 fragTexCoord;
    nointerpolation uint fragTextureLayer;
};

[shader("vertex")]
VSOutput vertMain(VSInput input)
{
    VSOutput output;
    output.pos = mul(globals.proj, mul(globals.view, mul(push.model, float4(input.inPosition, 1.0))));
    output.fragColor = input.inColor;
    output.fragTexCoord = input.inTexCoord;
    output.fragTextureLayer = input.inTextureLayer;
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput vertIn) : SV_TARGET
{
    float3 texCoord = float3(vertIn.fragTexCoord, float(vertIn.fragTextureLayer));
    return albedo.Sample(texCoord) * float4(vertIn.fragColor, 1.0);
}
