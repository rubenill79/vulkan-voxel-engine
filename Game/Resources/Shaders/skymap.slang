// Bakes the sky's colors into a small picture, once a frame: the sky is the same all round the sun, so the picture holds the angle from the
// sun's azimuth across and the height up (see skyMapDirection() in common.slang), and the surfaces that mirror the sky read it with one fetch
// (skyEnvironment()) instead of each working out the gradient and the glows. A compute shader, one thread per texel.
#include "common.slang"

[[vk::binding(0, 1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> skyMapOut;

[shader("compute")]
[numthreads(8, 8, 1)]
void skyMapBakeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uint(SKY_MAP_WIDTH) || id.y >= uint(SKY_MAP_HEIGHT))
    {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / float2(float(SKY_MAP_WIDTH), float(SKY_MAP_HEIGHT));
    skyMapOut[id.xy] = float4(skyGradient(skyMapDirection(uv)), 1.0);
}
