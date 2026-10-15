// The HDR mode's last pass: the swap chain's picture (scRGB: linear light in 16-bit floats, 1.0 is 80 nits) from the scene's and the menus'.
//
// The scene's values are what the shaders make, graded for the display: 1.0 is white as SDR shows it, and the highlights (the sun, the glitter of the water, lamps) are
// above it. The pass puts SDR white at the monitor's paper white level, keeps everything under 1.0 exactly as it was (so that the picture is the SDR one, only
// brighter or as bright as the system's SDR content), and rolls what is above 1.0 off toward the most the monitor can do, by the brightest channel so that a bright color
// keeps its hue instead of clipping toward yellow or white. The menus were drawn into a picture of their own (premultiplied, linear when read through the sRGB view)
// and are put over the scene at paper white.

[[vk::binding(0, 0)]] Texture2D<float4> sceneImage;
[[vk::binding(1, 0)]] Texture2D<float4> uiImage;
[[vk::binding(2, 0)]] SamplerState linearSampler;

struct OutputParams
{
    float2 targetSize; // the swap chain's size, in pixels
    float paperScale;  // paper white, in units of 80 nits (scRGB's 1.0)
    float headroom;    // the monitor's peak over paper white (at least 1)
};
[[vk::push_constant]] ConstantBuffer<OutputParams> params;

struct FullscreenOutput
{
    float4 pos : SV_Position;
};

// One triangle that covers the picture.
[shader("vertex")]
FullscreenOutput hdrVertMain(uint vertexIndex : SV_VertexID)
{
    float2 corner = float2((vertexIndex << 1) & 2, vertexIndex & 2);
    FullscreenOutput output;
    output.pos = float4(corner * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

// Above 1.0 the brightest channel is rolled off by tanh toward `headroom` (the slope is 1 where it starts, so there is no visible knee); the other channels follow it by the same
// factor.
float3 rollOff(float3 c, float headroom)
{
    if (headroom <= 1.001)
    {
        // (No room above white, the player's Highlights at 0: each channel is cut off at white, which is what the 8-bit picture of an SDR display does.)
        return min(c, float3(1.0, 1.0, 1.0));
    }
    float m = max(c.r, max(c.g, c.b));
    if (m <= 1.0)
    {
        return c;
    }
    float room = max(headroom - 1.0, 1.0e-3);
    float rolled = 1.0 + room * tanh((m - 1.0) / room);
    return c * (rolled / m);
}

[shader("fragment")]
float4 hdrFragMain(FullscreenOutput input) : SV_TARGET
{
    float2 uv = input.pos.xy / params.targetSize;
    float3 scene = sceneImage.SampleLevel(linearSampler, uv, 0).rgb;
    // (A NaN or an infinity in the scene would stay in a float picture and spread: it is nothing, as it was in the 8-bit one.)
    scene = select(isnan(scene), float3(0.0, 0.0, 0.0), clamp(scene, 0.0, 64.0));
    float3 color = rollOff(scene, params.headroom) * params.paperScale;

    float4 ui = uiImage.Load(int3(int2(input.pos.xy), 0));
    color = color * (1.0 - ui.a) + ui.rgb * params.paperScale;
    return float4(color, 1.0);
}
