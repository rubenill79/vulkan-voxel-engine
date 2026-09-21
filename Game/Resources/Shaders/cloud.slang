// The clouds: a few huge horizontal sheets, one above the other, each shaded from layered noise as it is drawn. They
// follow the camera around (a sheet is a quad under it, reaching far past the horizon), and the noise is looked up by
// world position, so the clouds stay put in the world while the sheet slides about, and drift with the wind.
// Drawn after everything else in the scene with the alpha blended, the sheet farthest from the camera first, so that
// from high up they lie over the ground with gaps to see it through, and from below they are in the sky.
// The pattern itself (and the shadows the clouds cast, in scene.slang) is in common.slang.
#include "common.slang"

struct CloudInput
{
    // xy: which corner of the sheet, from -1 to 1; z: which sheet, counting up from the lowest.
    [[vk::location(0)]] float3 inCorner;
};

struct CloudVertexOutput
{
    float4 pos : SV_Position;
    float3 world;
    nointerpolation float sheet;
};

// How far a sheet reaches from under the camera; well past the far plane.
static const float SHEET_EXTENT = 30000.0;

[shader("vertex")]
CloudVertexOutput cloudVertMain(CloudInput input)
{
    float3 world = float3(globals.cameraPosition.xy + input.inCorner.xy * SHEET_EXTENT,
                          globals.cloudLayout.x + input.inCorner.z * globals.cloudLayout.y);
    CloudVertexOutput output;
    output.pos = mul(globals.proj, mul(globals.view, float4(world, 1.0)));
    output.world = world;
    output.sheet = input.inCorner.z;
    return output;
}

[shader("fragment")]
float4 cloudFragMain(CloudVertexOutput input) : SV_TARGET
{
    float sheet = input.sheet;
    float threshold = cloudThreshold();
    float density = cloudDensityAt(input.world.xy, sheet);
    float alpha = cloudAlphaFromDensity(density);

    // Far away the clouds thin out into the sky rather than ending at a line. Where there is no cloud there is
    // nothing more to work out, which is much of the sky.
    float distanceFromCamera = length(input.world.xy - globals.cameraPosition.xy);
    alpha *= 1.0 - smoothstep(globals.cloudMore.y, globals.cloudMore.z, distanceFromCamera);
    alpha *= cloudSheetOpacity(sheet);
    if (alpha < 0.003)
    {
        discard;
    }

    // Which way is the sun, along the ground: the side of a cloud that faces it is brighter.
    float2 sunAlong = globals.sunDirection.xy;
    float sunAlongLength = length(sunAlong);
    float2 towardSun = sunAlongLength > 0.001 ? sunAlong / sunAlongLength : float2(1.0, 0.0);

    float lit;
    if (globals.cloudParams.z > 0.5)
    {
        // A square with cloud next to it on the sun's side is in that cloud's shade.
        float towardDensity = cloudDensityAt(input.world.xy + towardSun * CLOUD_CELL, sheet);
        lit = towardDensity > threshold ? 0.72 : 1.0;
    }
    else
    {
        // Compared with the density a little way toward the sun: thinner there means this is a sunlit edge.
        float towardDensity = cloudDensityAt(input.world.xy + towardSun * (0.06 * globals.cloudMore.x), sheet);
        lit = saturate(0.78 + (density - towardDensity) * 3.0);
    }

    // The clouds are white in daylight and dark at night, like the surfaces they hang over; the shaded parts are
    // bluish grey.
    float3 sunLight = globals.sunColor.rgb * saturate(globals.sunDirection.z + 0.1);
    float3 color = saturate(globals.ambientColor.rgb * 1.5 + sunLight) *
                   lerp(float3(0.66, 0.72, 0.88), float3(1.0, 1.0, 1.0), lit);
    if (globals.cameraPosition.z < input.world.z)
    {
        color *= 0.8; // seen from below, the underside
    }

    return float4(color, alpha);
}
