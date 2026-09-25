// Bakes the pattern of the blocky clouds into a picture, once a frame, for the squares around the camera: one texel for each
// square, one channel for each sheet, and the picture wraps (see CLOUD_MAP_SIZE in common.slang). The clouds' own shader, the
// clouds' shadows on the ground and the water that mirrors them then read the density of a square from it instead of each
// working the same noise out again. A compute shader, one thread per texel.
#define CLOUD_MAP_BAKE
#include "common.slang"

[[vk::binding(0, 1)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> cloudMapOut;

[shader("compute")]
[numthreads(8, 8, 1)]
void cloudMapBakeMain(uint3 id : SV_DispatchThreadID)
{
    int2 texel = int2(id.xy);
    float4 density = float4(0.0, 0.0, 0.0, 0.0);
    [unroll]
    for (int sheet = 0; sheet < CLOUD_SHEETS; ++sheet)
    {
        // The square this texel stands for: the one of the picture's range that wraps onto it.
        int2 origin = cloudMapOrigin(float(sheet));
        int2 cell = origin + ((texel - origin) & (CLOUD_MAP_SIZE - 1));
        density[sheet] = cloudCellNoise(float2(cell), float(sheet));
    }
    cloudMapOut[texel] = density;
}
