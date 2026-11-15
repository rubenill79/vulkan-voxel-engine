// The UI pass (Docs/adr/012-input-ui-and-gpu-timing.md, section D): Dear ImGui's draw data, drawn by the engine's own renderer.
//
// Vertices are pulled by address from the frame's vertex buffer, as the scene's are: ImGui's `ImDrawVert` is 20 bytes (position, texcoord and
// a colour packed as R, G, B, A in the low to the high byte), read here as five 32-bit words so that the layout does not depend on how a
// compiler packs a float2. Every draw command pushes the address of its own first vertex (the command's `VtxOffset` is added on the CPU),
// the slot of its texture in the bindless set, and the scale and translation that take ImGui's pixel coordinates to clip space.
// `Render/Include/UI/ImGuiRenderer.hpp` holds the C++ side of `Push`; the two must agree byte for byte.

[[vk::binding(0, 0)]] Texture2D<float4> textures[];
[[vk::binding(1, 0)]] SamplerState samplers[];

struct Push {
  uint64_t vertices;
  float2 scale;
  float2 translate;
  uint texture;
  uint sampler;
  uint flags;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

struct UiVertexOutput {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
  float4 color : COLOR0;
};

// SV_VertexID is the value of the index that was fetched (the draw has no base vertex: the command's offset is in the pushed address).
[shader("vertex")]
UiVertexOutput uiVertex(uint vertexId : SV_VertexID) {
  uint *vertex = (uint *)push.vertices + vertexId * 5;
  float2 position = float2(asfloat(vertex[0]), asfloat(vertex[1]));
  float2 uv = float2(asfloat(vertex[2]), asfloat(vertex[3]));
  uint packed = vertex[4];
  UiVertexOutput output;
  output.position = float4(position * push.scale + push.translate, 0.0, 1.0);
  output.uv = uv;
  output.color = float4(float(packed & 255u), float((packed >> 8) & 255u), float((packed >> 16) & 255u), float(packed >> 24)) / 255.0;
  return output;
}

float3 decodeSrgb(float3 encoded) {
  float3 low = encoded / 12.92;
  float3 high = pow((encoded + 0.055) / 1.055, float3(2.4));
  return select(encoded <= 0.04045, low, high);
}

// ImGui's colours are already encoded and meant to be blended as they are. When the target is an sRGB format its hardware encodes what the
// shader writes, so bit 0 of the flags asks the shader to decode first: the stored values come out as ImGui's (only the blending of the few
// edge pixels of anti-aliased text then happens in linear light).
[shader("fragment")]
float4 uiFragment(UiVertexOutput input) : SV_Target {
  float4 color = input.color * textures[NonUniformResourceIndex(push.texture)].Sample(samplers[NonUniformResourceIndex(push.sampler)], input.uv);
  if ((push.flags & 1u) != 0u) {
    color.rgb = decodeSrgb(color.rgb);
  }
  return color;
}
