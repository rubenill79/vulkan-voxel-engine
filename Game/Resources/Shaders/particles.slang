// The smoke, the steam and the sparks of the machines (Renderer::addEmitter()). Nothing is simulated: a particle is a camera-facing quad whose place, size and
// opacity are a function of its age alone, and its age follows from the time on the clock and its number, so a particle needs no memory between frames and the
// frame needs no vertex buffer (the vertex and the instance numbers are all there is, as for the rain and the lamps' halos).
//
// An emitter lets out `rate` particles a second, at the same moments for as long as the world's time runs (the particle numbered n is let out at (n + phase) /
// rate, so the newest is floor(time * rate - phase), and the instance's slot says how many before it this one is). It is drawn if it was let out while the
// emitter was on (its start and end are given on the same clock), and while it is younger than its kind's life: that is what a plume's shape is, a stream of
// particles at the places their ages give. Where one is by its age:
//   smoke: rises (the slower the older it is), is carried along by the wind (the clouds' own, in the same direction and by the same strength), wanders a little,
//          grows and fades, from nearly black to grey;
//   steam: the same, whiter, faster, and gone sooner;
//   sparks: thrown out and up in all directions, falling under gravity; small, hot, and added to the picture (the light's color above white in the HDR mode).
// What a particle is lit by is the sky and a part of the sun (the world has no more at this place that is cheap to find), as the rain is.
//
// Output is premultiplied (blend One, OneMinusSrcAlpha): smoke and steam blend over what is there, and a spark has alpha 0, which adds.
#include "common.slang"

static const int PER_EMITTER = 48;          // how many particles an emitter has the room for (PARTICLES_PER_EMITTER in Particles.hpp)
static const float PARTICLE_REACH = 192.0;  // blocks from the camera beyond which none is drawn (the emitters beyond are left out by the renderer too)

// By kind: 0 smoke, 1 steam, 2 sparks.
static const float PARTICLE_LIFE[3] = { 5.0, 2.6, 0.8 };     // seconds in the air
static const float PARTICLE_RATE[3] = { 7.0, 12.0, 20.0 };   // let out each second
static const float PARTICLE_SIZE[3] = { 0.22, 0.15, 0.045 }; // the radius it starts with, in blocks

static const float2 PARTICLE_CORNERS[6] = { float2(0.0, 0.0), float2(1.0, 0.0), float2(1.0, 1.0), float2(0.0, 0.0), float2(1.0, 1.0), float2(0.0, 1.0) };

struct ParticleOutput
{
    float4 pos : SV_Position;
    float2 uv;                        // where on the quad (0 to 1), turned with it
    nointerpolation float4 shade;     // rgb: the color it is drawn with (lit), a: how opaque (0 for a spark: it is added)
    nointerpolation float kind;
    nointerpolation float lump;       // a number from 0 to 1 that makes this one's shape different from the others'
};

// A random number from 0 to 1 for particle n of an emitter, one for each `which`.
float particleRandom(float n, float seed, float which)
{
    return hash21(float2(fmod(n, 4093.0) * 0.7317 + which * 131.7, seed * 91.3 + which * 17.9));
}

[shader("vertex")]
ParticleOutput particlesVertMain(uint vertexIndex : SV_VertexID, uint instanceIndex : SV_InstanceID)
{
    ParticleOutput output;
    output.pos = float4(2.0, 2.0, 2.0, 1.0); // (out of the picture: a particle that is not drawn)
    output.uv = float2(0.0, 0.0);
    output.shade = float4(0.0, 0.0, 0.0, 0.0);
    output.kind = 0.0;
    output.lump = 0.0;

    uint emitterIndex = instanceIndex / uint(PER_EMITTER);
    uint slot = instanceIndex % uint(PER_EMITTER);
    if (emitterIndex >= uint(globals.particleParams.x + 0.5))
    {
        return output;
    }
    // The emitter: xyz where, w the size it was given (0: the kind's); x when it began, y when it ended, z the rate (0: the kind's), w how strong; x the kind, y a number
    // that tells it from the others, z what its size and heights are multiplied by; and when it began and ended before that (if it did: x is above y if it did not).
    float4 spot = globals.particleEmitters[emitterIndex * 4u];
    float4 times = globals.particleEmitters[emitterIndex * 4u + 1u];
    float4 more = globals.particleEmitters[emitterIndex * 4u + 2u];
    float4 earlier = globals.particleEmitters[emitterIndex * 4u + 3u];
    int kind = clamp(int(more.x + 0.5), 0, 2);
    float life = PARTICLE_LIFE[kind];
    float rate = times.z > 0.0 ? times.z : PARTICLE_RATE[kind];
    float slots = min(float(PER_EMITTER), ceil(life * rate));
    if (float(slot) >= slots)
    {
        return output;
    }
    float span = slots / rate; // how long one stays: the kind's life, or less when the rate would put more in the air than there is room for
    float seed = fmod(more.y, 997.0);
    float scale = max(more.z, 0.05);

    float time = globals.cloudParams.x;
    float phase = hash21(float2(seed * 3.1 + 5.0, 17.0));
    float n = floor(time * rate - phase) - float(slot);
    float born = (n + phase) / rate;
    float age = time - born;
    bool wasOn = (born >= times.x && born <= times.y) || (born >= earlier.x && born <= earlier.y);
    if (age < 0.0 || age >= span || !wasOn)
    {
        return output;
    }
    // Fewer of them when the player asks for less (the same ones always: it is the particle's own number that is looked at).
    if (particleRandom(n, seed, 0.0) >= globals.particleParams.y)
    {
        return output;
    }

    float f = age / span;
    float r1 = particleRandom(n, seed, 1.0);
    float r2 = particleRandom(n, seed, 2.0);
    float r3 = particleRandom(n, seed, 3.0);
    float r4 = particleRandom(n, seed, 4.0);
    float r5 = particleRandom(n, seed, 5.0);
    float r6 = particleRandom(n, seed, 6.0);
    float r7 = particleRandom(n, seed, 7.0);
    float size = (spot.w > 0.0 ? spot.w : PARTICLE_SIZE[kind]) * scale;
    float3 eye = globals.cameraPosition.xyz;
    float3 light = globals.ambientColor.rgb * 1.5 + globals.sunColor.rgb * 0.5;
    float luminance = dot(light, float3(0.2126, 0.7152, 0.0722));

    float3 center;
    float radius;
    float3 color;
    float alpha = 0.0;
    if (kind == 2)
    {
        float angle = 6.2831853 * r1;
        float outward = (0.3 + 1.5 * r2) * scale;
        float upward = (1.6 + 2.0 * r3) * scale;
        center = spot.xyz + float3(cos(angle) * outward * age, sin(angle) * outward * age, upward * age - 4.5 * scale * age * age);
        radius = size * (1.0 - 0.6 * f);
        float glow = (1.0 - f) * (1.0 - f);
        // Hot, then red as it cools; lights, so brighter than white where the display has room.
        color = float3(1.0, 0.42 + 0.38 * (1.0 - f), 0.1 + 0.22 * (1.0 - f)) * (2.6 * glow) * lightGain(1.0) * saturate(times.w);
    }
    else
    {
        bool steam = kind == 1;
        // (A little different for each, but not much: where a faster one catches up with the slower ones before it they bunch into balls with gaps between.)
        float rise = (steam ? 2.0 : 1.05) * (1.0 + 0.16 * (r2 - 0.5)) * scale;
        float height = rise * age * (1.0 - (steam ? 0.45 : 0.28) * f);
        float2 wind = globals.cloudLayout.zw;
        float2 drift = wind * (steam ? 0.045 : 0.075) * age * (0.25 + 0.75 * f);
        float swirlSize = (steam ? 0.08 : 0.17) * (0.3 + f) * scale;
        float2 swirl = swirlSize * float2(sin(age * 1.35 + 6.2831853 * r3), cos(age * 1.05 + 6.2831853 * r4));
        float2 spread = (float2(r5, r7) - 0.5) * 0.12 * f * scale;
        center = spot.xyz + float3(drift + swirl + spread, height);
        radius = size * (1.0 + (steam ? 4.5 : 3.8) * sqrt(f)) * (0.8 + 0.4 * r1);
        // Faint when it comes out and again as it thins out; the most in the first half.
        float envelope = smoothstep(0.0, 0.06, f) * (1.0 - smoothstep(0.25, 1.0, f));
        alpha = (steam ? 0.4 : 0.5) * envelope * saturate(times.w);
        if (steam)
        {
            color = float3(0.95, 0.96, 0.98) * saturate(0.2 + 1.1 * luminance);
        }
        else
        {
            // Nearly black where it comes out of a fire, grey as it spreads; dark at night, since the sky and the sun are what light it.
            color = lerp(float3(0.15, 0.14, 0.135), float3(0.52, 0.52, 0.54), sqrt(f)) * (0.1 + light);
        }
    }

    // Not so close to the camera that one puff fills the picture, and gone at the far end of the reach and in haze.
    float away = distance(center, eye);
    float seen = smoothstep(0.8, 3.0, away) * (1.0 - smoothstep(PARTICLE_REACH * 0.75, PARTICLE_REACH, away));
    if (globals.airParams.x > 0.5)
    {
        seen *= exp(-airOpticalDepth(eye, center));
    }
    alpha *= seen;
    color *= seen;
    if (seen <= 0.001)
    {
        return output;
    }

    float2 corner = PARTICLE_CORNERS[vertexIndex] - 0.5;
    float angle = r7 * 6.2831853 + (r6 - 0.5) * 1.6 * age;
    float cs = cos(angle);
    float sn = sin(angle);
    float2 turned = float2(corner.x * cs - corner.y * sn, corner.x * sn + corner.y * cs);
    float3 right = normalize(globals.cameraRight.xyz);
    float3 up = normalize(globals.cameraUp.xyz);
    float3 position = center + (right * turned.x + up * turned.y) * (2.0 * radius);
    output.pos = mul(globals.proj, mul(globals.view, float4(position, 1.0)));
    output.uv = PARTICLE_CORNERS[vertexIndex];
    output.shade = float4(color, alpha);
    output.kind = float(kind);
    output.lump = r1;
    return output;
}

[shader("fragment")]
float4 particlesFragMain(ParticleOutput input) : SV_TARGET
{
    float2 p = (input.uv - 0.5) * 2.0;
    float fromMiddle = length(p);
    if (input.kind > 1.5)
    {
        // A spark: a round bright core, added.
        float core = 1.0 - smoothstep(0.0, 1.0, fromMiddle);
        return float4(input.shade.rgb * core * core, 0.0);
    }
    // A soft puff (a bell, so that those that overlap make a column and not a string of discs), a little lumpy so that two of them are not the same, and gone at the quad's edge.
    float mask = exp(-3.2 * fromMiddle * fromMiddle) * (1.0 - smoothstep(0.75, 1.0, fromMiddle));
    float lumpy = valueNoise(input.uv * 3.5 + input.lump * 17.0);
    float alpha = saturate(input.shade.a * mask * lerp(0.7, 1.3, lumpy));
    return float4(input.shade.rgb * alpha, alpha);
}
