// Works out, once a frame, how much of the air's scattering the sun reaches: for a grid of rays through the picture (one for each of
// AIR_MAP_WIDTH x AIR_MAP_HEIGHT points of it) and, along each, for a series of distances, the share of the light scattered up to that
// distance that comes from air the sun lights (through the clouds, and past the shadows of the terrain), the rest being in shadow. The
// scene and the sky read it (litAirShare() in common.slang), which is how the shafts of light are made without every pixel following its
// own ray through the air. A compute shader, one thread for each ray, that walks the ray out to the far end.
#define AIR_MAP_BAKE
#include "common.slang"

[[vk::binding(0, 1)]] [[vk::image_format("rgba8")]] RWTexture2DArray<float4> airMapOut;

[shader("compute")]
[numthreads(8, 8, 1)]
void airMapBakeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uint(AIR_MAP_WIDTH) || id.y >= uint(AIR_MAP_HEIGHT))
    {
        return;
    }

    // The ray through the middle of this point of the picture (see the sky's shader: the corners are at -1 and 1, and y is up).
    float2 uv = (float2(id.xy) + 0.5) / float2(float(AIR_MAP_WIDTH), float(AIR_MAP_HEIGHT));
    float2 corner = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float3 dir = normalize(globals.cameraForward.xyz + globals.cameraRight.xyz * corner.x + globals.cameraUp.xyz * corner.y);
    float3 eye = globals.cameraPosition.xyz;

    float transmittance = 1.0;
    float lit = 0.0;
    float start = 0.0;
    for (int slice = 0; slice <= AIR_MAP_DEPTH; ++slice)
    {
        // The stretch from the last distance to the end of this one, worked out at its middle. (Slice 0 is the stretch up to the
        // nearest distance, which has no layer of its own: it only adds to the ones after it.)
        float end = airMapDistance(float(slice));
        float stepLength = end - start;
        float3 p = airPoint(eye + dir * (start + 0.5 * stepLength));
        float scatter = 1.0 - exp(-airDensity(p.z) * stepLength);
        lit += transmittance * scatter * sunReaching(p);
        transmittance *= 1.0 - scatter;
        start = end;

        if (slice >= 1)
        {
            // The share up to here: what was lit, out of all that was scattered (every point lit gives one minus the transmittance).
            float share = saturate(lit / max(1.0 - transmittance, 1e-4));
            airMapOut[uint3(id.xy, uint(slice - 1))] = float4(share, 0.0, 0.0, 1.0);
        }
    }
}
