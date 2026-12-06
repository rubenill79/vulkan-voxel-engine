// The atmosphere (Docs/adr/020-the-atmosphere.md): Hillaire's 2020 sky with Bruneton's 2017 transmittance parametrisation, as four entry points of full-screen passes.
//
//   transmittanceFragment  a 256 x 64 table of the light's transmittance from a point to the top of the atmosphere along a ray, by `r` and `mu`
//   multiScatterFragment   a 32 x 32 table of Psi, the light of every order after the first, by the sun's cosine and the radius
//   compositeFragment      the scene's colour times the transmittance of the air between the camera and the surface, plus the light scattered into the ray
//
// The C++ side is `Core/Include/Atmosphere/Atmosphere.hpp` (the model, and **the reference** that the tests hold this to: every formula here has its twin there, and the table
// mappings are the same functions) and `Render/Include/Atmosphere/AtmosphereTypes.hpp` (the structures below). Radiances are per unit of the sun's illuminance until the end
// of the composite, which multiplies by it. Lengths are metres and coefficients per metre. The numbers that are differences of large ones (the height over the planet, the
// distance to the top) are made from the form `(a - b) (a + b)` or from the ray's closest approach to the centre, so that a float holds them at the scale of a planet.

[[vk::binding(0, 0)]] Texture2D<float4> textures[];
[[vk::binding(1, 0)]] SamplerState samplers[];

struct AtmosphereConstants {
  // Per metre (xyz) and the scale height in metres (w).
  float4 rayleigh;
  float4 mieScattering;
  // Mie absorption per metre (xyz) and Henyey-Greenstein's g (w).
  float4 mieAbsorption;
  // Ozone absorption per metre (xyz) and the height of the layer's middle (w).
  float4 ozone;
  // x the planet's radius, y the top's, z the camera's height over the surface, w the ozone layer's half-width.
  float4 shape;
  // xyz the ground's albedo.
  float4 albedo;
  // xyz a unit vector toward the sun, in the axes of the camera's frame; w the sun's angular radius.
  float4 sun;
  // xyz the sun's illuminance (pi times the scene's sun colour); w 1 when the multiple scattering is added.
  float4 sunLight;
  // xyz the unit vector from the planet's centre to the camera, in the same axes; w the cosine to that vertical of the ray that just touches the planet (negative).
  float4 up;
  // The view ray of a pixel is rayX * ndc.x + rayY * ndc.y + rayZ, in the same axes (the camera's turn, the field of view and the y flip made in double); rayX.w the near plane.
  float4 rayX;
  float4 rayY;
  float4 rayZ;
  // The star and the spheres that can shadow the air (ADR 028): xyz the middle from the camera in the same axes, w the radius, metres; the first sphere with no radius ends the list.
  float4 star;
  float4 occluders[4];
};

struct Push {
  uint64_t constants;
  uint transmittance;
  uint multiScatter;
  uint scene;
  uint depth;
  uint sampler;
  uint padding;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

static const float pi = 3.14159265358979;
static const float transmittanceWidth = 256.0;
static const float transmittanceHeight = 64.0;
static const float multiScatterSize = 32.0;
static const uint transmittanceSteps = 40;
static const uint multiScatterDirections = 64;
static const uint multiScatterSteps = 20;
// The composite's march: one step for each `metresPerSkyStep` of path, from `minSkySteps` to `maxSkySteps` (the same numbers as `Atmosphere.hpp`'s).
static const uint minSkySteps = 4;
static const uint maxSkySteps = 16;
static const float metresPerSkyStep = 2500.0;
static const float goldenAngle = 2.399963229728653;

struct Air {
  float3 rayleighScattering;
  float rayleighScale;
  float3 mieScattering;
  float mieScale;
  float3 mieAbsorption;
  float mieG;
  float3 ozoneAbsorption;
  float ozoneCenter;
  float ozoneHalfWidth;
  float radius;
  float top;
};

Air loadAir(AtmosphereConstants *c) {
  Air a;
  a.rayleighScattering = c->rayleigh.xyz;
  a.rayleighScale = c->rayleigh.w;
  a.mieScattering = c->mieScattering.xyz;
  a.mieScale = c->mieScattering.w;
  a.mieAbsorption = c->mieAbsorption.xyz;
  a.mieG = c->mieAbsorption.w;
  a.ozoneAbsorption = c->ozone.xyz;
  a.ozoneCenter = c->ozone.w;
  a.ozoneHalfWidth = c->shape.w;
  a.radius = c->shape.x;
  a.top = c->shape.y;
  return a;
}

// ---- Profiles ----

float3 extinctionAt(Air a, float height) {
  float h = max(height, 0.0);
  float rayleighDensity = exp(-h / a.rayleighScale);
  float mieDensity = exp(-h / a.mieScale);
  float ozoneDensity = max(0.0, 1.0 - abs(h - a.ozoneCenter) / a.ozoneHalfWidth);
  return a.rayleighScattering * rayleighDensity + (a.mieScattering + a.mieAbsorption) * mieDensity + a.ozoneAbsorption * ozoneDensity;
}

// The two scattering coefficients apart, for their phase functions: x the Rayleigh's, y the Mie's, as rgb each.
void scatteringAt(Air a, float height, out float3 rayleigh, out float3 mie) {
  float h = max(height, 0.0);
  rayleigh = a.rayleighScattering * exp(-h / a.rayleighScale);
  mie = a.mieScattering * exp(-h / a.mieScale);
}

float rayleighPhase(float cosTheta) { return 3.0 / (16.0 * pi) * (1.0 + cosTheta * cosTheta); }

float miePhase(float g, float cosTheta) {
  float g2 = g * g;
  float k = 3.0 / (8.0 * pi) * (1.0 - g2) / (2.0 + g2);
  return k * (1.0 + cosTheta * cosTheta) / pow(1.0 + g2 - 2.0 * g * cosTheta, 1.5);
}

// ---- Geometry ----

// The distance from `r` to a ray's point `t` along it, as a ray from radius `r` whose cosine to the vertical is `mu`: sqrt(r^2 + 2 r mu t + t^2) in the form that does not
// subtract two large numbers.
float radiusAlong(float r, float mu, float t) {
  float along = r + mu * t;
  return sqrt(along * along + t * t * max(1.0 - mu * mu, 0.0));
}

// The distance from `r`, along `mu`, to the sphere of radius `top`.
float distanceToTop(Air a, float r, float mu) {
  float perp = r * sqrt(max(1.0 - mu * mu, 0.0));
  float disc = (a.top - perp) * (a.top + perp);
  return max(-r * mu + sqrt(max(disc, 0.0)), 0.0);
}

bool hitsPlanet(Air a, float r, float mu) {
  float perp = r * sqrt(max(1.0 - mu * mu, 0.0));
  return mu < 0.0 && perp < a.radius;
}

float distanceToPlanet(Air a, float r, float mu) {
  float perp = r * sqrt(max(1.0 - mu * mu, 0.0));
  float disc = (a.radius - perp) * (a.radius + perp);
  return -r * mu - sqrt(max(disc, 0.0));
}

// ---- The two tables ----

float unitToSub(float x, float n) { return 0.5 / n + x * (1.0 - 1.0 / n); }
float subToUnit(float u, float n) { return (u - 0.5 / n) / (1.0 - 1.0 / n); }

float horizonDistance(Air a) { return sqrt((a.top - a.radius) * (a.top + a.radius)); }

float2 transmittanceUv(Air a, float r, float mu) {
  float clampedR = clamp(r, a.radius, a.top);
  float horizon = horizonDistance(a);
  float rho = sqrt(max((clampedR - a.radius) * (clampedR + a.radius), 0.0));
  float d = distanceToTop(a, clampedR, clamp(mu, -1.0, 1.0));
  float dMin = a.top - clampedR;
  float dMax = rho + horizon;
  float xMu = dMax > dMin ? (d - dMin) / (dMax - dMin) : 0.0;
  float xR = horizon > 0.0 ? rho / horizon : 0.0;
  return float2(unitToSub(saturate(xMu), transmittanceWidth), unitToSub(saturate(xR), transmittanceHeight));
}

float2 multiScatterUv(Air a, float r, float sunMu) {
  float x = 0.5 + 0.5 * clamp(sunMu, -1.0, 1.0);
  float y = saturate((r - a.radius) / (a.top - a.radius));
  return float2(unitToSub(x, multiScatterSize), unitToSub(y, multiScatterSize));
}

// The light that reaches a point of radius `r` whose sun has cosine `sunMu` to the vertical: the transmittance table's value, and nothing where the planet is in the way.
float3 sunLightAt(Air a, float r, float sunMu) {
  float perp = r * sqrt(max(1.0 - sunMu * sunMu, 0.0));
  if (sunMu < 0.0 && perp < a.radius) {
    return float3(0.0, 0.0, 0.0);
  }
  return textures[NonUniformResourceIndex(push.transmittance)].SampleLevel(samplers[NonUniformResourceIndex(push.sampler)], transmittanceUv(a, r, sunMu), 0.0).rgb;
}

// The integral of `source * exp(-extinction * s)` over a step of length `dt` with the source and the extinction held at the step's middle: (S - S T) / sigma, which is
// `S dt` as the extinction goes to nothing.
float3 stepIntegral(float3 source, float3 extinction, float3 stepTransmittance, float dt) {
  float3 safe = max(extinction, float3(1.0e-12, 1.0e-12, 1.0e-12));
  return select(extinction > 1.0e-12, (source - source * stepTransmittance) / safe, source * dt);
}

// ---- The full-screen triangle ----

struct FullscreenOutput {
  float4 position : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
FullscreenOutput atmosphereVertex(uint vertexId : SV_VertexID) {
  float2 corner = float2(float((vertexId << 1) & 2), float(vertexId & 2));
  FullscreenOutput output;
  output.position = float4(corner * 2.0 - 1.0, 0.0, 1.0);
  output.uv = corner;
  return output;
}

// ---- The transmittance table ----

[shader("fragment")]
float4 transmittanceFragment(FullscreenOutput input) : SV_Target {
  AtmosphereConstants *c = (AtmosphereConstants *)push.constants;
  Air a = loadAir(c);
  float xMu = saturate(subToUnit(input.uv.x, transmittanceWidth));
  float xR = saturate(subToUnit(input.uv.y, transmittanceHeight));
  float horizon = horizonDistance(a);
  float rho = xR * horizon;
  float r = sqrt(rho * rho + a.radius * a.radius);
  float dMin = a.top - r;
  float dMax = rho + horizon;
  float d = dMin + xMu * (dMax - dMin);
  float mu = d <= 0.0 ? 1.0 : clamp((horizon * horizon - rho * rho - d * d) / (2.0 * r * d), -1.0, 1.0);
  float dt = d / float(transmittanceSteps);
  float3 depth = float3(0.0, 0.0, 0.0);
  [loop]
  for (uint i = 0; i < transmittanceSteps; ++i) {
    float t = (float(i) + 0.5) * dt;
    depth += extinctionAt(a, radiusAlong(r, mu, t) - a.radius);
  }
  return float4(exp(-depth * dt), 1.0);
}

// ---- The multiple-scattering table ----

float3 goldenDirection(uint k) {
  float z = 1.0 - (2.0 * float(k) + 1.0) / float(multiScatterDirections);
  float ring = sqrt(max(0.0, 1.0 - z * z));
  float phi = float(k) * goldenAngle;
  return float3(ring * cos(phi), z, ring * sin(phi));
}

[shader("fragment")]
float4 multiScatterFragment(FullscreenOutput input) : SV_Target {
  AtmosphereConstants *c = (AtmosphereConstants *)push.constants;
  Air a = loadAir(c);
  float x = saturate(subToUnit(input.uv.x, multiScatterSize));
  float y = saturate(subToUnit(input.uv.y, multiScatterSize));
  float sunMu = 2.0 * x - 1.0;
  // The table's lowest row is a metre over the surface and not on it: from the surface itself every ray down has length 0 and the ground's bounce, most of what the light near the
  // ground is made of, would be skipped for the whole row.
  float r = max(a.radius + y * (a.top - a.radius), a.radius + 1.0);
  float3 origin = float3(0.0, r, 0.0);
  float3 sun = float3(sqrt(max(0.0, 1.0 - sunMu * sunMu)), sunMu, 0.0);
  float3 secondOrder = float3(0.0, 0.0, 0.0);
  float3 transfer = float3(0.0, 0.0, 0.0);
  [loop]
  for (uint k = 0; k < multiScatterDirections; ++k) {
    float3 omega = goldenDirection(k);
    bool ground = hitsPlanet(a, r, omega.y);
    float rayLength = ground ? distanceToPlanet(a, r, omega.y) : distanceToTop(a, r, omega.y);
    if (rayLength <= 0.0) {
      continue;
    }
    float dt = rayLength / float(multiScatterSteps);
    float3 throughput = float3(1.0, 1.0, 1.0);
    float3 radiance = float3(0.0, 0.0, 0.0);
    float3 again = float3(0.0, 0.0, 0.0);
    [loop]
    for (uint i = 0; i < multiScatterSteps; ++i) {
      float3 point = origin + omega * ((float(i) + 0.5) * dt);
      float rp = sqrt(dot(point, point));
      float height = rp - a.radius;
      float3 rayleigh;
      float3 mie;
      scatteringAt(a, height, rayleigh, mie);
      float3 scattering = rayleigh + mie;
      float3 extinction = extinctionAt(a, height);
      float3 stepT = exp(-extinction * dt);
      float3 light = sunLightAt(a, rp, dot(point, sun) / rp);
      // The sun's light scattered once and isotropically (1 / 4 pi: the mean over the sphere's directions cancels the 4 pi), and the share of a step's scattering that scatters on.
      radiance += throughput * stepIntegral(light * scattering / (4.0 * pi), extinction, stepT, dt);
      again += throughput * stepIntegral(scattering, extinction, stepT, dt);
      throughput *= stepT;
    }
    if (ground) {
      float3 hit = origin + omega * rayLength;
      float sunCos = dot(hit, sun) / sqrt(dot(hit, hit));
      radiance += throughput * sunLightAt(a, a.radius, sunCos) * max(sunCos, 0.0) * c->albedo.xyz / pi;
    }
    secondOrder += radiance;
    transfer += again;
  }
  float count = float(multiScatterDirections);
  float3 psi = (secondOrder / count) / (float3(1.0, 1.0, 1.0) - transfer / count);
  return float4(psi, 1.0);
}

// ---- Eclipses (ADR 028): what a sphere takes of the star's disk; the twin of `stars::visibleFraction` and of the scene shader's, in single precision ----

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
  float x = ((d - big) * (d + big) + r * r) / (2.0 * d);
  float y = sqrt(max((r - x) * (r + x), 0.0));
  float ratio = big / r;
  return saturate((circleSegment(atan2(y, x)) + ratio * ratio * circleSegment(atan2(y, d - x))) / pi);
}

// What is visible of the star from `point` (from the camera) past the spheres that can shadow the air.
float starVisible(AtmosphereConstants *c, float3 point) {
  float visible = 1.0;
  [loop]
  for (uint i = 0; i < 4; ++i) {
    float4 occluder = c->occluders[i];
    if (!(occluder.w > 0.0)) {
      break;
    }
    float3 toStar = c->star.xyz - point;
    float starDistance = length(toStar);
    float3 to = occluder.xyz - point;
    float distance = length(to);
    if (!(distance < starDistance)) {
      continue;
    }
    float apart = 2.0 * asin(saturate(0.5 * length(toStar / starDistance - to / distance)));
    visible *= 1.0 - coveredFraction(asin(saturate(c->star.w / starDistance)), asin(saturate(occluder.w / distance)), apart);
  }
  return visible;
}

// ---- The composite ----

[shader("fragment")]
float4 compositeFragment(FullscreenOutput input) : SV_Target {
  AtmosphereConstants *c = (AtmosphereConstants *)push.constants;
  Air a = loadAir(c);
  int3 pixel = int3(int2(input.position.xy), 0);
  float4 sceneColor = textures[NonUniformResourceIndex(push.scene)].Load(pixel);
  float depth = textures[NonUniformResourceIndex(push.depth)].Load(pixel).r;

  float2 ndc = input.uv * 2.0 - 1.0;
  float3 ray = c->rayX.xyz * ndc.x + c->rayY.xyz * ndc.y + c->rayZ.xyz;
  float rayLength = length(ray);
  float3 view = ray / rayLength;
  float3 up = c->up.xyz;
  float3 sun = c->sun.xyz;
  float height = c->shape.z;
  float r0 = a.radius + height;
  float mu = dot(view, up);
  float sunUp = dot(sun, up);
  float viewSun = dot(view, sun);

  // The path in the atmosphere, in `s`: the distance along the ray from its closest approach to the planet's centre, `tc` from the camera. The ray's radius at `s` is
  // sqrt(perp^2 + s^2), whatever the scale.
  float tc = -r0 * mu;
  float perp = r0 * sqrt(max(1.0 - mu * mu, 0.0));
  if (perp >= a.top) {
    return sceneColor;
  }
  float halfChord = sqrt((a.top - perp) * (a.top + perp));
  float sStart = max(-halfChord, -tc);
  float sEnd = halfChord;
  bool planet = mu < c->up.w;
  if (planet) {
    sEnd = min(sEnd, -sqrt(max((a.radius - perp) * (a.radius + perp), 0.0)));
  }
  if (depth > 0.0) {
    // Reverse-Z with an infinite far plane: depth = near / (distance along the camera's forward axis).
    sEnd = min(sEnd, c->rayX.w / depth * rayLength - tc);
  }
  if (sEnd <= sStart) {
    return sceneColor;
  }

  float pathLength = sEnd - sStart;
  float phaseRayleigh = rayleighPhase(viewSun);
  float phaseMie = miePhase(a.mieG, viewSun);
  float closestToSun = r0 * sunUp + tc * viewSun;
  // The samples are denser at the end of the path that is lower over the planet, where the air is: toward the camera for a ray that goes up, toward the surface for one that
  // goes down.
  float lowStart = sqrt(perp * perp + sStart * sStart);
  float lowEnd = sqrt(perp * perp + sEnd * sEnd);
  bool denseAtEnd = lowEnd < lowStart;
  float3 throughput = float3(1.0, 1.0, 1.0);
  float3 radiance = float3(0.0, 0.0, 0.0);
  float previous = 0.0;
  uint steps = clamp(uint(ceil(pathLength / metresPerSkyStep)), minSkySteps, maxSkySteps);
  [loop]
  for (uint i = 0; i < steps; ++i) {
    float u = float(i + 1) / float(steps);
    float warped = denseAtEnd ? 1.0 - (1.0 - u) * (1.0 - u) : u * u;
    float next = warped;
    float dt = (next - previous) * pathLength;
    float s = sStart + (0.5 * (next + previous)) * pathLength;
    previous = next;
    float rp = sqrt(perp * perp + s * s);
    float sampleHeight = rp - a.radius;
    float sunMu = (closestToSun + s * viewSun) / rp;
    float3 rayleigh;
    float3 mie;
    scatteringAt(a, sampleHeight, rayleigh, mie);
    float3 extinction = extinctionAt(a, sampleHeight);
    float3 stepT = exp(-extinction * dt);
    float3 source = sunLightAt(a, rp, sunMu) * (rayleigh * phaseRayleigh + mie * phaseMie);
    if (c->sunLight.w > 0.5) {
      float3 psi = textures[NonUniformResourceIndex(push.multiScatter)].SampleLevel(samplers[NonUniformResourceIndex(push.sampler)], multiScatterUv(a, rp, sunMu), 0.0).rgb;
      source += psi * (rayleigh + mie);
    }
    // What a sphere takes of the star's light at the sample, from the light scattered once and many times over alike (ADR 028 section C).
    source *= starVisible(c, view * (tc + s));
    radiance += throughput * stepIntegral(source, extinction, stepT, dt);
    throughput *= stepT;
  }
  float3 color = sceneColor.rgb * throughput + c->sunLight.xyz * radiance;
  if (depth == 0.0 && !planet) {
    // The sun's disk, over the sky only: the radiance that makes its illuminance over its solid angle, as the air leaves it, held under what a half float holds.
    float radius = c->sun.w;
    if (radius > 0.0 && viewSun > cos(radius)) {
      float3 disk = c->sunLight.xyz / (pi * radius * radius) * throughput;
      color += min(disk, float3(60000.0, 60000.0, 60000.0));
    }
  }
  return float4(color, sceneColor.a);
}
