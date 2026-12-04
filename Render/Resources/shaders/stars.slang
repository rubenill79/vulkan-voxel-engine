// Stars (Docs/adr/021-stars-and-the-night-sky.md): every star of the catalogue's prefix as a quad of a few pixels with a Gaussian point-spread function, added to the scene's HDR
// image where nothing was drawn (the pipeline's depth test: a star is at depth 0, the cleared depth, and a surface is above it).
//
// The C++ side is `Render/Include/Stars/StarTypes.hpp` (the structures below). A star is at infinity: only its direction in the root frame's axes matters, and the camera's three
// axes in those axes (made in double, with the field of view and the y flip) turn it into a place on the screen with three dot products. Its brightness is physical: the sun's
// illuminance (pi times the scene's sun colour, pre-exposed) times the star's fraction of it (the catalogue's magnitude and colour index, made on the CPU) spread by the Gaussian so
// that **the pixels' radiance times the pixel's solid angle adds up to the star's illuminance**, whatever the resolution.

struct StarConstants {
  // xyz the camera's right axis in the root frame's axes; w 1 / (tan(fov / 2) * aspect).
  float4 viewX;
  // xyz the camera's up axis; w 1 / tan(fov / 2).
  float4 viewY;
  // xyz the direction the camera looks along.
  float4 viewZ;
  // xyz the sun's illuminance; w one over the solid angle of a pixel at the middle of the view.
  float4 light;
  // x the Gaussian's sigma in pixels; y the half size of a star's quad in pixels; z the cosine to the vertical of the ray that just touches the planet (a star below it is hidden; -2 for no planet).
  float4 shape;
  // xyz the unit vector from the planet's centre to the camera, in the root's axes.
  float4 up;
  // xy two over the extent in pixels (the size of a pixel in clip space); zw the extent.
  float4 pixel;
};

struct Star {
  // xyz a unit direction in the root's axes; w the magnitude.
  float4 direction;
  // xyz the colour times the star's illuminance as a fraction of the sun's.
  float4 light;
};

struct Push {
  uint64_t constants;
  uint64_t stars;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

static const float pi = 3.14159265358979;
// The most radiance a fragment adds: the HDR image is a half float, whose largest number is 65504, and the Sun seen as a point from past a few astronomical units would be over it
// (the atmosphere composite clamps the sun's disk to the same number).
static const float maxStarRadiance = 60000.0;

struct StarOutput {
  float4 position : SV_Position;
  // From the star's centre to the fragment, in pixels.
  float2 offset : TEXCOORD0;
  float3 light : TEXCOORD1;
};

[shader("vertex")]
StarOutput starVertex(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID) {
  StarConstants *c = (StarConstants *)push.constants;
  Star *stars = (Star *)push.stars;
  Star star = stars[instanceId];
  float3 d = star.direction.xyz;

  float vx = dot(d, c->viewX.xyz);
  float vy = dot(d, c->viewY.xyz);
  float vz = dot(d, c->viewZ.xyz);

  // Two triangles: (0, 1, 2) and (3, 4, 5) with corners (-1,-1) (1,-1) (-1,1) / (-1,1) (1,-1) (1,1).
  float cornerX = (vertexId == 1 || vertexId == 4 || vertexId == 5) ? 1.0 : -1.0;
  float cornerY = (vertexId == 2 || vertexId == 3 || vertexId == 5) ? 1.0 : -1.0;
  float2 corner = float2(cornerX, cornerY);

  StarOutput output;
  output.offset = corner * c->shape.y;
  output.light = star.light.xyz;
  // Hidden by the planet, behind the camera or far outside the screen: a position outside the clip volume, so that nothing is drawn.
  bool hidden = dot(d, c->up.xyz) < c->shape.z || vz <= 1.0e-6;
  float2 ndc = float2(vx * c->viewX.w, -vy * c->viewY.w) / max(vz, 1.0e-6);
  if (hidden || max(abs(ndc.x), abs(ndc.y)) > 1.5) {
    output.position = float4(0.0, 0.0, 2.0, 1.0);
    return output;
  }
  // The y flip is in `ndc` (clip space has y down); a corner is a number of pixels away in clip space, and the quad is flat (w is 1) at depth 0.
  output.position = float4(ndc + corner * c->shape.y * c->pixel.xy, 0.0, 1.0);
  return output;
}

[shader("fragment")]
float4 starFragment(StarOutput input) : SV_Target {
  StarConstants *c = (StarConstants *)push.constants;
  float sigma = c->shape.x;
  float variance = sigma * sigma;
  float g = exp(-dot(input.offset, input.offset) / (2.0 * variance)) / (2.0 * pi * variance);
  // Radiance = illuminance * g / (the pixel's solid angle).
  float3 radiance = input.light * c->light.xyz * (g * c->light.w);
  return float4(min(radiance, maxStarRadiance), 0.0);
}
