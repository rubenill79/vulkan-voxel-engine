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
  // The star and the spheres that may stand in front of it (ADR 028): xyz the middle from the camera, w the radius, metres.
  float4 star;
  float4 occluders[8];
};

struct DrawData {
  float4 axisX;
  float4 axisY;
  float4 axisZ;
  float4 offset;
  float4 baseColor;
  // The hand-over between voxel chunks and far tiles (ADR 017 section D): x the mode (0 none, 1 a tile, 2 a chunk), y the distance up to which
  // chunks are whole, z the distance from which they are gone, w the drop of a tile inside y; `down` is the unit vector toward the planet's centre.
  float4 handOver;
  float4 down;
  // How the draw is lit (ADR 025): `light` xyz the unit vector from it to its star (zero for the frame's own sun), w the factor on the sun and ambient light; `ownSun` its own sun colour,
  // used when w is 1; and what it gives off itself.
  float4 light;
  float4 ownSun;
  float4 emission;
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
// The most radiance the scene pass writes: the HDR image is a half float, whose largest number is 65504, and a star's surface is far over it.
static const float maxSceneRadiance = 60000.0;

// ---- Eclipses (ADR 028): what a sphere takes of the star's disk; the twin of `stars::visibleFraction`, in single precision ----

static const float pi = 3.14159265358979;

// `a - sin a cos a`: a circle's segment of half angle `a` over the radius squared; below 0.3 from its series, where the two terms nearly cancel.
float circleSegment(float a) {
  if (a < 0.3) {
    float a2 = a * a;
    return a * a2 * (2.0 / 3.0 - a2 * (2.0 / 15.0 - a2 * (4.0 / 315.0)));
  }
  return a - sin(a) * cos(a);
}

// The fraction of a disk of angular radius `r` that one of angular radius `big` covers when their middles are `d` apart.
float coveredFraction(float r, float big, float d) {
  if (d >= r + big) {
    return 0.0;
  }
  if (d <= big - r) {
    return 1.0;
  }
  if (d <= r - big) {
    return (big / r) * (big / r);
  }
  // The lens: the segment of each disk beyond the common chord, `x` from the star's middle toward the other's and `2 y` long.
  float x = ((d - big) * (d + big) + r * r) / (2.0 * d);
  float y = sqrt(max((r - x) * (r + x), 0.0));
  float ratio = big / r;
  return saturate((circleSegment(atan2(y, x)) + ratio * ratio * circleSegment(atan2(y, d - x))) / pi);
}

// What is visible of the star from `point` (from the camera) past the occluders of the frame that `mask` names.
float starVisible(FrameConstants *frame, uint mask, float3 point) {
  float3 toStar = frame->star.xyz - point;
  float starDistance = length(toStar);
  float r = asin(saturate(frame->star.w / starDistance));
  float visible = 1.0;
  [loop]
  for (uint i = 0; i < 8; ++i) {
    if ((mask & (1u << i)) == 0u) {
      continue;
    }
    float4 occluder = frame->occluders[i];
    float3 to = occluder.xyz - point;
    float distance = length(to);
    if (!(distance < starDistance)) {
      continue;
    }
    // The angle between the two middles from the chord between the unit vectors, which holds small angles that an arccosine of their product would not.
    float apart = 2.0 * asin(saturate(0.5 * length(toStar / starDistance - to / distance)));
    visible *= 1.0 - coveredFraction(r, asin(saturate(occluder.w / distance)), apart);
  }
  return visible;
}

// ---- The scene pass ----

struct SceneVertexOutput {
  float4 position : SV_Position;
  float3 normal : NORMAL;
  float2 uv : TEXCOORD0;
  // Where the point is from the camera, before a tile's drop: the distance the hand-over is a function of.
  float3 fromCamera : TEXCOORD1;
  nointerpolation uint draw : DRAW;
};

// The weight of the hand-over: 0 up to `inner`, 1 from `outer`, the smooth cubic between (the same as `planet::handOverWeight`).
float handOverWeight(float inner, float outer, float distance) {
  float t = saturate((distance - inner) / (outer - inner));
  return t * t * (3.0 - 2.0 * t);
}

// Interleaved gradient noise (Jimenez 2014): a value in [0, 1) for a pixel, not correlated with its neighbours' in a way the eye picks out.
float interleavedGradientNoise(float2 pixel) {
  return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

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
  float3 placed = fromCamera;
  if (draw.handOver.x > 0.5 && draw.handOver.x < 1.5) {
    // A tile: down toward the planet's centre by `drop`, less as the distance from the camera passes `inner` and none from `outer` on.
    float t = handOverWeight(draw.handOver.y, draw.handOver.z, length(fromCamera));
    placed = fromCamera + draw.down.xyz * (draw.handOver.w * (1.0 - t));
  }
  SceneVertexOutput output;
  output.position = frame->viewProjection0 * placed.x + frame->viewProjection1 * placed.y + frame->viewProjection2 * placed.z +
                    frame->viewProjection3;
  output.normal = draw.axisX.xyz * normal.x + draw.axisY.xyz * normal.y + draw.axisZ.xyz * normal.z;
  output.uv = uv;
  output.fromCamera = fromCamera;
  output.draw = drawId;
  return output;
}

[shader("fragment")]
float4 sceneFragment(SceneVertexOutput input) : SV_Target {
  FrameConstants *frame = (FrameConstants *)push.frame;
  DrawData *draws = (DrawData *)push.draws;
  DrawData draw = draws[input.draw];
  if (draw.handOver.x > 1.5) {
    // A chunk: kept with the probability 1 - t, by a noise of the pixel, so that it dissolves into the tile that rises to meet it, with no blending.
    float t = handOverWeight(draw.handOver.y, draw.handOver.z, length(input.fromCamera));
    if (interleavedGradientNoise(input.position.xy) >= 1.0 - t) {
      discard;
    }
  }
  float4 color = draw.baseColor;
  if (draw.baseColorTexture != noTexture) {
    color *= textures[NonUniformResourceIndex(draw.baseColorTexture)].Sample(samplers[NonUniformResourceIndex(draw.baseColorSampler)], input.uv);
  }
  float3 normal = normalize(input.normal);
  float3 toStar = any(draw.light.xyz != 0.0) ? draw.light.xyz : frame->sunDirection.xyz;
  float diffuse = max(dot(normal, toStar), 0.0);
  // The spheres that stand between this point and the star take their share of the sun's light (ADR 028); the mask is the draw's.
  uint mask = uint(draw.offset.w);
  if (mask != 0u && diffuse > 0.0) {
    diffuse *= starVisible(frame, mask, input.fromCamera);
  }
  float3 sun = draw.ownSun.w > 0.0 ? draw.ownSun.xyz : frame->sunColor.rgb;
  float3 light = (frame->ambientColor.rgb * draw.emission.w + sun * diffuse) * draw.light.w;
  return float4(min(color.rgb * light + draw.emission.rgb, maxSceneRadiance), color.a);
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
