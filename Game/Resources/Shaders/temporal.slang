// The temporal upscaler's two passes, after the scene was drawn smaller than the window with its projection moved by a sub-pixel jitter that differs from frame
// to frame (Renderer: the Halton sequence):
//
//  motionFragMain: a motion vector for every pixel the scene drew, for what does not move by itself: where the surface under the pixel was on the last frame's picture,
//                  from its depth and the two cameras (the vector is last position minus this one, in the picture's units: 0 to 1 across).
//  taauFragMain:   for every pixel of the window's picture: this frame's samples around it weighed by how near they are (the jitter moves where each pixel was
//                  sampled), the history reprojected by the motion vector (Catmull-Rom) and held to the range of this frame's neighbours (what a moving thing
//                  leaves behind is cut off), and a blend of the two that keeps most of the history. The result is the next frame's history, and what is shown (the
//                  sharpening pass of upscale.slang puts it in the swap chain image).
//
// Everything works on the values as they are on the display (gamma encoded), as FSR 1's passes do. In the HDR mode the scene's picture is linear light in a float format
// (`linearInput`): what is read of it gets the sRGB curve (extended above 1), and the history is kept in those values.

struct TemporalParams
{
    float2 renderSize;   // the scene's picture, in pixels
    float2 outputSize;   // the window's
    float2 jitterPixels; // how far the picture was moved this frame, in pixels of the scene's picture (right and down)
    float2 jitterNdc;    // the same in clip space (x to the right, y up)
    float4x4 reproject;  // this frame's jittered clip space (with depth) to the last frame's clip space (without its jitter)
    float reset;         // 1 when there is no history to trust: the picture is just this frame's
    float linearInput;   // 1 when the scene's picture is linear light (the HDR mode)
    float pad1;
    float pad2;
};
[[vk::push_constant]] ConstantBuffer<TemporalParams> params;

[[vk::binding(0, 0)]] Texture2D<float4> colorImage;
[[vk::binding(1, 0)]] Texture2D<float> depthImage;
[[vk::binding(2, 0)]] Texture2D<float2> motionImage;
[[vk::binding(3, 0)]] Texture2D<float4> historyImage;
[[vk::binding(4, 0)]] SamplerState linearSampler;

struct FullscreenOutput
{
    float4 pos : SV_Position;
};

[shader("vertex")]
FullscreenOutput temporalVertMain(uint vertexIndex : SV_VertexID)
{
    float2 corner = float2((vertexIndex << 1) & 2, vertexIndex & 2);
    FullscreenOutput output;
    output.pos = float4(corner * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float2 motionFragMain(FullscreenOutput input) : SV_TARGET
{
    int2 pixel = int2(input.pos.xy);
    float depth = depthImage.Load(int3(pixel, 0));
    float2 uv = (float2(pixel) + 0.5) / params.renderSize;
    // (The picture is drawn with a flipped viewport: clip y goes up while the rows go down.)
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 previous = mul(params.reproject, float4(ndc, depth, 1.0));
    float2 previousNdc = previous.xy / previous.w;
    float2 previousUv = float2(previousNdc.x * 0.5 + 0.5, 0.5 - previousNdc.y * 0.5);
    // Where this pixel's surface is without the jitter.
    float2 currentUv = uv - float2(params.jitterNdc.x * 0.5, -params.jitterNdc.y * 0.5);
    return previousUv - currentUv;
}

// The scene's pixel as the display's values: read through the gamma view in SDR, encoded here when the picture is linear.
float3 loadScene(int2 k)
{
    float3 c = colorImage.Load(int3(k, 0)).rgb;
    if (params.linearInput > 0.5)
    {
        c = max(c, 0.0);
        c = select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
    }
    return c;
}

float3 toYCoCg(float3 c)
{
    return float3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

float3 fromYCoCg(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// The history at a place, Catmull-Rom filtered with five bilinear taps (the usual cheap form: the corners are left out).
float3 sampleHistory(float2 uv)
{
    float2 position = uv * params.outputSize;
    float2 center = floor(position - 0.5) + 0.5;
    float2 f = position - center;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 offset12 = w2 / w12;
    float2 uv0 = (center - 1.0) / params.outputSize;
    float2 uv3 = (center + 2.0) / params.outputSize;
    float2 uv12 = (center + offset12) / params.outputSize;
    float3 result = historyImage.SampleLevel(linearSampler, float2(uv12.x, uv0.y), 0).rgb * (w12.x * w0.y);
    result += historyImage.SampleLevel(linearSampler, float2(uv0.x, uv12.y), 0).rgb * (w0.x * w12.y);
    result += historyImage.SampleLevel(linearSampler, float2(uv12.x, uv12.y), 0).rgb * (w12.x * w12.y);
    result += historyImage.SampleLevel(linearSampler, float2(uv3.x, uv12.y), 0).rgb * (w3.x * w12.y);
    result += historyImage.SampleLevel(linearSampler, float2(uv12.x, uv3.y), 0).rgb * (w12.x * w3.y);
    float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(result / weight, 0.0);
}

[shader("fragment")]
float4 taauFragMain(FullscreenOutput input) : SV_TARGET
{
    float2 uv = input.pos.xy / params.outputSize;
    // Where this output pixel is in the scene's picture, in its pixels.
    float2 q = uv * params.renderSize;
    // The scene's pixel k was sampled at k + 0.5 - jitter: the one nearest to q is in the middle of the 3 by 3 that is looked at.
    int2 center = int2(floor(q + params.jitterPixels));
    int2 last = int2(params.renderSize) - 1;

    float3 sum = 0.0;
    float weightSum = 0.0;
    float3 low = 1.0e9;
    float3 high = -1.0e9;
    float nearest = 2.0;
    int2 nearestPixel = clamp(center, 0, last);
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            int2 k = clamp(center + int2(dx, dy), 0, last);
            float2 samplePosition = float2(center + int2(dx, dy)) + 0.5 - params.jitterPixels;
            float2 d = samplePosition - q;
            // (A gaussian a little narrower than a pixel: narrower is sharper once the history has settled, wider is steadier in motion.)
            float w = exp(-5.0 * dot(d, d));
            float3 c = loadScene(k);
            sum += c * w;
            weightSum += w;
            float3 y = toYCoCg(c);
            low = min(low, y);
            high = max(high, y);
            float depth = depthImage.Load(int3(k, 0));
            if (depth < nearest)
            {
                nearest = depth;
                nearestPixel = k;
            }
        }
    }
    float3 current = sum / max(weightSum, 1.0e-4);

    // The motion of the nearest surface of the neighbourhood (the one that is on top at an edge).
    float2 previousUv = uv + motionImage.Load(int3(nearestPixel, 0));
    float3 history = sampleHistory(previousUv);
    // What the history may be: the range of this frame's neighbours, a little widened.
    float3 historyY = toYCoCg(history);
    float3 widen = 0.04;
    historyY = clamp(historyY, low - widen, high + widen);
    history = fromYCoCg(historyY);

    bool onPicture = all(previousUv > 0.0) && all(previousUv < 1.0);
    // Most of the picture is kept; the more the pixel is off the range, or moves, the more is taken from this frame.
    float alpha = 0.1;
    float2 moved = (previousUv - uv) * params.outputSize;
    alpha = lerp(alpha, 0.35, saturate(length(moved) / 6.0));
    if (!onPicture || params.reset > 0.5)
    {
        alpha = 1.0;
    }
    return float4(lerp(history, current, alpha), 1.0);
}
