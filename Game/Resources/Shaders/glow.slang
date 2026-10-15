// The glow of the lamps: a soft halo around each lamp's light (the ones the renderer was given with addPointLight(), the same list that lights the world: `lightPositions`
// and `lightColors`), as a lamp looks through a little haze or a lens, which is what makes a lamp read as a light and not as a pale ball. Each is a quad that always
// faces the camera, made by the shader from the vertex and instance numbers, added to what is there (a halo adds light: it never darkens), depth tested so that what is
// in front of the lamp hides it, and not written.
//
// It is mostly for the dark: by day the sky's own light drowns it, so it is kept small then (`lightParams.z` is the player's strength for it).
#include "common.slang"

static const float2 CORNERS[6] = { float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0), float2(-1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0) };

struct GlowOutput
{
    float4 pos : SV_Position;
    float2 offset;                  // from the lamp, in halves of the halo's width (-1 to 1)
    nointerpolation float3 color;   // what the halo adds at its middle
};

[shader("vertex")]
GlowOutput glowVertMain(uint vertexIndex : SV_VertexID, uint instanceIndex : SV_InstanceID)
{
    GlowOutput output;
    output.pos = float4(2.0, 2.0, 2.0, 1.0); // (out of the picture: no halo)
    output.offset = float2(0.0, 0.0);
    output.color = float3(0.0, 0.0, 0.0);

    float strength = globals.lightParams.z;
    if (int(instanceIndex) >= int(globals.lightParams.x + 0.5) || strength <= 0.0)
    {
        return output;
    }
    float4 lamp = globals.lightPositions[instanceIndex];
    float3 light = globals.lightColors[instanceIndex].rgb;
    float3 eye = globals.cameraPosition.xyz;
    float3 toLamp = lamp.xyz - eye;
    float range = length(toLamp);
    if (range < 0.5)
    {
        return output;
    }
    float3 viewDirection = toLamp / range;

    // How much light it adds at its middle: by how bright the lamp is (a lamp of 6 reaches nearly all of it), a little by day and all of it in the dark, less far away
    // and less through haze.
    float peak = max(light.r, max(light.g, light.b));
    float3 hue = light / max(peak, 1e-4);
    float amount = strength * 0.9 * saturate(0.25 + 0.25 * log2(1.0 + peak));
    float ambient = dot(globals.ambientColor.rgb, float3(0.3333, 0.3333, 0.3333));
    amount *= 0.12 + 0.88 * (1.0 - smoothstep(0.06, 0.35, ambient));
    amount *= 1.0 - smoothstep(200.0, 500.0, range);
    if (globals.airParams.x > 0.5)
    {
        amount *= exp(-airOpticalDepth(eye, lamp.xyz));
    }

    // How big: more for a lamp that reaches farther, and never less than a little over a pixel's worth of the screen at any distance (a lamp far off is still a point of light).
    float size = max(clamp(0.8 + 0.06 * lamp.w, 0.9, 3.0), range * 0.012);
    // Brought a little toward the camera, so that the lamp's own bulb (and the post it is on) do not cut the middle of its halo.
    float3 center = lamp.xyz - viewDirection * min(0.5, range * 0.25);
    float3 right = normalize(globals.cameraRight.xyz);
    float3 up = normalize(globals.cameraUp.xyz);
    float2 corner = CORNERS[vertexIndex];
    float3 world = center + (right * corner.x + up * corner.y) * size;

    output.pos = mul(globals.proj, mul(globals.view, float4(world, 1.0)));
    output.offset = corner;
    output.color = hue * (amount * lightGain(1.0)); // (brighter than white where the display has room, as the lamp is)
    return output;
}

[shader("fragment")]
float4 glowFragMain(GlowOutput input) : SV_TARGET
{
    // A smooth falloff that is exactly nothing at the quad's edge (so that no square shows), with a tighter, brighter core. (Not quantized in blocky style: a halo in
    // steps read as a pale square patch.)
    float d2 = dot(input.offset, input.offset);
    float d = sqrt(d2);
    float halo = exp(-3.2 * d) * smoothstep(1.0, 0.55, d);
    float core = exp(-d2 * 16.0);
    float3 rgb = input.color * (halo * 0.55 + core * 0.45);
    // The middle is whiter, as a bright light is to the eye.
    rgb += float3(1.0, 1.0, 1.0) * (core * core * 0.18 * dot(input.color, float3(0.3333, 0.3333, 0.3333)));
    return float4(rgb, 0.0);
}
