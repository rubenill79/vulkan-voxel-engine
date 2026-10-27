// The scene pass and the present pass (Docs/adr/010-drawing-a-scene.md, sections E and F).
//
// Everything in this file is "large-world safe" by having no world position in it: a draw's `offset` is where the model's origin is from
// the camera, made in double by the CPU and cast last, and the view matrix has no translation. Vertices are pulled by address from the
// mesh pool (32 bytes: position, normal, texcoord), and the draw's data and the frame's constants are read through pointers, so
// the only descriptor set is the bindless one (textures at binding 0, the sampler table at binding 1). `Render/Include/Scene/SceneTypes.hpp`
// holds the C++ side of these structs; the two must agree byte for byte.

[[vk::binding(0, 0)]] Texture2D<float4> textures[];
[[vk::binding(1, 0)]] SamplerState samplers[];

struct FrameConstants {
  float4 viewProjection0;
  float4 viewProjection1;
  float4 viewProjection2;
  float4 viewProjection3;
  float4 sunDirection;
  float4 sunColor;
  float4 ambientColor;
};

struct DrawData {
  float4 axisX;
  float4 axisY;
  float4 axisZ;
  float4 offset;
  float4 baseColor;
  uint64_t vertexAddress;
  uint baseColorTexture;
  uint baseColorSampler;
};

struct Push {
  uint64_t frame;
  uint64_t draws;
  uint texture;
  uint sampler;
  float exposure;
  uint flags;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

static const uint noTexture = 0xFFFFFFFF;

// ---- The scene pass ----

struct SceneVertexOutput {
  float4 position : SV_Position;
  float3 normal : NORMAL;
  float2 uv : TEXCOORD0;
  nointerpolation uint draw : DRAW;
};

// SV_VulkanInstanceID is Vulkan's InstanceIndex, which includes the draw's firstInstance (the draw's index in `draws`); Slang's SV_InstanceID
// leaves it out, and every draw would read the first one's data. SV_VertexID leaves out the base vertex in the same way: harmless here, since
// a mesh's vertices are reached by `draw.vertexAddress` and every draw has a base vertex of 0, but a draw with one needs SV_VulkanVertexID.
[shader("vertex")]
SceneVertexOutput sceneVertex(uint vertexId : SV_VertexID, uint drawId : SV_VulkanInstanceID) {
  FrameConstants *frame = (FrameConstants *)push.frame;
  DrawData *draws = (DrawData *)push.draws;
  DrawData draw = draws[drawId];
  // The vertex is read as eight floats, so the layout does not depend on how a compiler packs a float3.
  float *vertex = (float *)draw.vertexAddress + vertexId * 8;
  float3 position = float3(vertex[0], vertex[1], vertex[2]);
  float3 normal = float3(vertex[3], vertex[4], vertex[5]);
  float2 uv = float2(vertex[6], vertex[7]);
  float3 fromCamera = draw.axisX.xyz * position.x + draw.axisY.xyz * position.y + draw.axisZ.xyz * position.z + draw.offset.xyz;
  SceneVertexOutput output;
  output.position = frame->viewProjection0 * fromCamera.x + frame->viewProjection1 * fromCamera.y + frame->viewProjection2 * fromCamera.z +
                    frame->viewProjection3;
  output.normal = draw.axisX.xyz * normal.x + draw.axisY.xyz * normal.y + draw.axisZ.xyz * normal.z;
  output.uv = uv;
  output.draw = drawId;
  return output;
}

[shader("fragment")]
float4 sceneFragment(SceneVertexOutput input) : SV_Target {
  FrameConstants *frame = (FrameConstants *)push.frame;
  DrawData *draws = (DrawData *)push.draws;
  DrawData draw = draws[input.draw];
  float4 color = draw.baseColor;
  if (draw.baseColorTexture != noTexture) {
    color *= textures[NonUniformResourceIndex(draw.baseColorTexture)].Sample(samplers[NonUniformResourceIndex(draw.baseColorSampler)], input.uv);
  }
  float3 normal = normalize(input.normal);
  float diffuse = max(dot(normal, frame->sunDirection.xyz), 0.0);
  float3 light = frame->ambientColor.rgb + frame->sunColor.rgb * diffuse;
  return float4(color.rgb * light, color.a);
}

// ---- The present pass ----

struct PresentVertexOutput {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
PresentVertexOutput presentVertex(uint vertexId : SV_VertexID) {
  float2 corner = float2(float((vertexId << 1) & 2), float(vertexId & 2));
  PresentVertexOutput output;
  output.position = float4(corner * 2.0 - 1.0, 0.0, 1.0);
  output.uv = corner;
  return output;
}

float3 encodeSrgb(float3 linearColor) {
  float3 low = linearColor * 12.92;
  float3 high = 1.055 * pow(linearColor, float3(1.0 / 2.4)) - 0.055;
  return select(linearColor <= 0.0031308, low, high);
}

[shader("fragment")]
float4 presentFragment(PresentVertexOutput input) : SV_Target {
  float3 hdr = textures[NonUniformResourceIndex(push.texture)].Sample(samplers[NonUniformResourceIndex(push.sampler)], input.uv).rgb * push.exposure;
  // Reinhard's curve: 0 stays 0 and the brightest values approach 1.
  float3 mapped = hdr / (1.0 + hdr);
  if ((push.flags & 1) != 0) {
    mapped = encodeSrgb(mapped);
  }
  return float4(mapped, 1.0);
}
