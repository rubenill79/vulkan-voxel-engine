// The rings of a body (Docs/adr/027-rings.md): one full-screen pass for each ringed body, which reads the scene's image and depth and writes a new image.
//
// For each pixel the view ray meets the ring plane (the body's equator). The bands are averaged over the width the pixel has there in radius, so that a band or a gap narrower than a pixel
// keeps its share. Where the ring is nearer than the surface the pixel shows, the pixel is the ring's light plus what comes through of what was there. The body's shadow falls on the ring,
// and the ring's on the surface the pixel shows. Lengths are in the body's radius. The C++ side is `Render/Include/Rings/RingTypes.hpp` (the structure below), and a band's light is
// `stars::ringReflectance` (`Core/Src/Stars/Rings.cpp`), which the tests hold this to.

[[vk::binding(0, 0)]] Texture2D<float4> textures[];

struct RingConstants {
  // The view ray of a pixel is rayX * ndc.x + rayY * ndc.y + rayZ, in the root frame's axes, rayZ a unit vector: its parameter is the distance forward. rayX.w the near plane in metres.
  float4 rayX;
  float4 rayY;
  float4 rayZ;
  // xyz the camera from the body's centre, in body radii; w its height over the ring plane.
  float4 camera;
  // xyz the ring plane's normal; w 1 over the body's radius in metres.
  float4 normal;
  // xyz toward the body's star; w the size of its sine over the ring plane.
  float4 sun;
  // xyz what a white surface facing the star would show there, in the rings' hue; w the number of bands.
  float4 light;
  // xy two over the extent in pixels; z how far from the body, in radii, a surface takes the rings' shadow.
  float4 pixel;
  // Inner and outer radius (body radii), optical depth, albedo.
  float4 bands[16];
};

struct Push {
  uint64_t constants;
  uint scene;
  uint depth;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

// The most the pass writes: the HDR image is a half float (`scene::maxSceneRadiance`).
static const float maxRadiance = 60000.0;
// A sine under this is a ray or a sun in the ring plane.
static const float flatness = 1.0e-6;
// The narrowest a pixel's width in radius is taken to be, in body radii.
static const float narrowest = 1.0e-7;
// The least sine of the sun over the plane that widens a pixel's footprint in its shadow.
static const float flattestShadow = 0.05;

struct FullscreenOutput {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
FullscreenOutput ringVertex(uint vertexId : SV_VertexID) {
  float2 corner = float2(float((vertexId << 1) & 2), float(vertexId & 2));
  FullscreenOutput output;
  output.position = float4(corner * 2.0 - 1.0, 0.0, 1.0);
  output.uv = corner;
  return output;
}

// The I/F of a band seen with the viewer and the sun at the sines mu and mu0 over the plane: single scattering in a thin slab.
float reflectance(float albedo, float opticalDepth, float mu, float mu0, bool litSide) {
  if (mu < flatness || mu0 < flatness) {
    return 0.0;
  }
  if (litSide) {
    return 2.0 * albedo * mu0 / (mu + mu0) * (1.0 - exp(-opticalDepth * (1.0 / mu + 1.0 / mu0)));
  }
  // `2 A mu0 / (mu0 - mu) (exp(-tau / mu0) - exp(-tau / mu))`, written so that the two sines may be close or equal.
  float shallow = exp(-opticalDepth / max(mu, mu0));
  float x = opticalDepth * abs(mu0 - mu) / (mu * mu0);
  float g = x < 0.01 ? 1.0 - x * (0.5 - x / 6.0) : (1.0 - exp(-x)) / x;
  return 2.0 * albedo * (opticalDepth / mu) * shallow * g;
}

// The share of a pixel's footprint, `width` wide around `radius`, that a band covers. Made from the band's edges relative to the radius, so that a footprint inside a band is exactly 1.
float share(float4 band, float radius, float width) {
  float low = max(band.x - radius, -0.5 * width);
  float high = min(band.y - radius, 0.5 * width);
  return max(high - low, 0.0) / width;
}

// Whether the body (the unit sphere) stands between a point and its star.
bool behindBody(float3 p, float3 sun) {
  float along = dot(p, sun);
  return along < 0.0 && dot(p, p) - along * along < 1.0;
}

[shader("fragment")]
float4 ringFragment(FullscreenOutput input) : SV_Target {
  RingConstants *c = (RingConstants *)push.constants;
  int3 at = int3(int2(input.position.xy), 0);
  float4 behind = textures[NonUniformResourceIndex(push.scene)].Load(at);
  float depth = textures[NonUniformResourceIndex(push.depth)].Load(at).r;

  float2 ndc = input.uv * 2.0 - 1.0;
  float3 ray = c->rayX.xyz * ndc.x + c->rayY.xyz * ndc.y + c->rayZ.xyz;
  float3 n = c->normal.xyz;
  float3 camera = c->camera.xyz;
  float3 sun = c->sun.xyz;
  float sunSine = c->sun.w;
  uint count = uint(c->light.w);
  // What is behind, held to the limit: a pixel that the rings neither cross nor shade comes out as it went in.
  float3 colour = min(behind.rgb, float3(maxRadiance));

  // Reverse-Z with an infinite far plane: a surface is near / depth forward; none where the depth is cleared.
  bool surface = depth > 0.0;
  float surfaceAt = surface ? c->rayX.w / depth * c->normal.w : 0.0;

  // The ring's shadow on the surface the pixel shows.
  if (surface && sunSine >= flatness) {
    float3 p = camera + surfaceAt * ray;
    float toPlane = -dot(p, n) / dot(sun, n);
    if (toPlane > 0.0 && dot(p, p) <= c->pixel.z * c->pixel.z && !behindBody(p, sun)) {
      float radius = length(p + toPlane * sun);
      // The pixel's width at the surface, spread over the plane by the sun's slant.
      float width = max(surfaceAt * length(c->rayY.xyz) * c->pixel.y / max(sunSine, flattestShadow), narrowest);
      float lost = 0.0;
      for (uint i = 0; i < count; ++i) {
        float4 band = c->bands[i];
        lost += share(band, radius, width) * (1.0 - exp(-band.z / sunSine));
      }
      colour *= 1.0 - lost;
    }
  }

  // The ring in front of it.
  float slope = dot(ray, n);
  float mu = abs(slope) / length(ray);
  if (mu >= flatness) {
    float t = -c->camera.w / slope;
    if (t > 0.0 && (!surface || t < surfaceAt)) {
      float3 p = camera + t * ray;
      float radius = length(p);
      // How far the point on the plane moves for one pixel across and one down: `t (e - ray (e . n) / (ray . n))` for the ray's change `e`.
      float3 across = t * (c->rayX.xyz - ray * (dot(c->rayX.xyz, n) / slope)) * c->pixel.x;
      float3 down = t * (c->rayY.xyz - ray * (dot(c->rayY.xyz, n) / slope)) * c->pixel.y;
      float width = max(length(float2(dot(p, across), dot(p, down))) / max(radius, narrowest), narrowest);
      // The viewer sees the lit face when the camera and the sun are on one side of the plane.
      bool lit = c->camera.w * dot(sun, n) > 0.0;
      float own = 0.0;
      float lost = 0.0;
      for (uint i = 0; i < count; ++i) {
        float4 band = c->bands[i];
        float part = share(band, radius, width);
        if (part > 0.0) {
          own += part * reflectance(band.w, band.z, mu, sunSine, lit);
          lost += part * (1.0 - exp(-band.z / mu));
        }
      }
      if (behindBody(p, sun)) {
        own = 0.0;
      }
      colour = own * c->light.rgb + (1.0 - lost) * colour;
    }
  }
  return float4(min(colour, float3(maxRadiance)), behind.a);
}
