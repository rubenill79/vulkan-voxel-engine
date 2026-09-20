// Declarations shared by the game's shaders: the vertex layout, the per-frame uniforms and the model transform.
// Each shader #includes this file and still compiles to a SPIR-V module of its own.

// The mesh vertex inputs. The locations must match Vertex and InstanceData in the C++ code.
struct VSInput
{
    // Vertex binding 0: the mesh's vertices.
    [[vk::location(0)]] float3 inPosition;
    [[vk::location(1)]] float3 inColor;
    [[vk::location(2)]] float2 inTexCoord;
    [[vk::location(3)]] uint inTextureLayer;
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
};
[[vk::binding(0, 0)]] ConstantBuffer<GlobalUniforms> globals;

// model * (position, 1), written out column by column so it doesn't depend on matrix layout rules.
float4 modelToWorld(float3 position, float4 column0, float4 column1, float4 column2, float4 column3)
{
    return column0 * position.x + column1 * position.y + column2 * position.z + column3;
}
