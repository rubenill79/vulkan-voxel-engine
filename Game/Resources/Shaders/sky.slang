// The sky: one triangle that covers the whole picture, drawn first, and shaded by looking up which way each pixel points. What
// is in the sky (the gradient, the sun, the moon, the stars) is in common.slang, since the water mirrors it too.
#include "common.slang"

struct SkyVertexOutput
{
    float4 pos : SV_Position;
    float3 direction; // the way the pixel looks, in the world (not a unit vector until it has been normalized)
};

[shader("vertex")]
SkyVertexOutput skyVertMain(uint vertexIndex : SV_VertexID)
{
    // Vertices 0, 1 and 2 are the corners (-1, -1), (3, -1) and (-1, 3): a triangle that covers the square from -1 to 1
    // and a lot more.
    float2 corner = float2(float((vertexIndex << 1) & 2), float(vertexIndex & 2)) * 2.0 - 1.0;
    SkyVertexOutput output;
    output.pos = float4(corner, 1.0, 1.0);
    // (The picture is drawn moved by a sub-pixel jitter for the temporal upscaler, which the rest of the scene has in its projection: the rays follow it.)
    float2 jitter = globals.fadeMore.yz;
    output.direction = globals.cameraForward.xyz + globals.cameraRight.xyz * (corner.x - jitter.x) + globals.cameraUp.xyz * (corner.y - jitter.y);
    return output;
}

[shader("fragment")]
float4 skyFragMain(SkyVertexOutput input) : SV_TARGET
{
    float3 direction = normalize(input.direction);
    // How many radians a pixel covers here: it keeps the stars and the edges of the sun and moon from being thinner than that.
    float pixel = length(fwidth(direction));
    // In a reflection of the terrain the sky has no alpha: that is how the water knows where the sun and the moon are not hidden.
    // The glow around the sun is scattered by the air, which the sun doesn't reach everywhere: behind clouds and mountains it is dim.
    float glow = airSunShare(globals.cameraPosition.xyz, direction, input.pos.xy);
    return float4(skyColorAt(direction, pixel, 1.0, glow), globals.waterParams.w > 0.5 ? 0.0 : 1.0);
}
