// Shrinks the depth buffer of a finished frame to a small picture of how far away the surfaces are, for occlusion
// culling (see OcclusionBuffer): each part of the picture is the farthest distance drawn in the block of pixels it
// stands for. A compute shader, one thread per part.

struct ReduceParams
{
    uint2 inputSize;   // the depth image's size, in pixels
    uint2 outputSize;  // the picture's size, in parts
    // The depth buffer holds (-a + b / distance) for a perspective projection whose matrix has a at [2][2] and b at
    // [3][2]: x is a, y is b, which turns a depth back into the distance along the view direction.
    float2 depthTerms;
    // 1 to write the depths as they are (the sun's shadow map is orthographic: its depth is already linear).
    float raw;
};
[[vk::push_constant]] ConstantBuffer<ReduceParams> params;

[[vk::binding(0, 0)]] Texture2D<float> depthImage;
[[vk::binding(1, 0)]] RWStructuredBuffer<float> distances;

[shader("compute")]
[numthreads(8, 8, 1)]
void depthReduceMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= params.outputSize.x || id.y >= params.outputSize.y)
    {
        return;
    }

    // The pixels this part stands for.
    uint firstX = id.x * params.inputSize.x / params.outputSize.x;
    uint lastX = max((id.x + 1) * params.inputSize.x / params.outputSize.x, firstX + 1);
    uint firstY = id.y * params.inputSize.y / params.outputSize.y;
    uint lastY = max((id.y + 1) * params.inputSize.y / params.outputSize.y, firstY + 1);

    // The largest depth is the farthest surface: where nothing was drawn it is 1.
    float farthest = 0.0;
    for (uint y = firstY; y < lastY; ++y)
    {
        for (uint x = firstX; x < lastX; ++x)
        {
            farthest = max(farthest, depthImage.Load(int3(x, y, 0)));
        }
    }

    distances[id.y * params.outputSize.x + id.x] =
        params.raw > 0.5 ? farthest : params.depthTerms.y / (farthest + params.depthTerms.x);
}
