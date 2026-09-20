struct VSInput
{
    // Vertex binding 0: the mesh's vertices.
    float3 inPosition;
    float3 inColor;
    float2 inTexCoord;
    uint inTextureLayer;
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
};
[[vk::binding(0, 0)]] ConstantBuffer<GlobalUniforms> globals;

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
    // model * (position, 1), written out column by column so it doesn't depend on matrix layout rules.
    float3 p = input.inPosition;
    float4 world = input.inModelColumn0 * p.x + input.inModelColumn1 * p.y + input.inModelColumn2 * p.z +
                   input.inModelColumn3;

    VSOutput output;
    output.pos = mul(globals.proj, mul(globals.view, world));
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
