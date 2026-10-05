// The scene as the camera sees it: lit, textured, shadowed geometry. Used by the opaque and the translucent
// pipelines (the translucent one only differs in how the result is blended).
#include "common.slang"

// Set 0 binding 3: the reflections of the terrain in the water, a layer for each mirror: what the world looks like from the
// other side of the water's plane, at half the screen's size or so, mirrored left to right (see MirrorView). Alpha is 0 where
// there is only sky.
[[vk::binding(3, 0)]] Sampler2DArray mirrorMap;

// Set 1: per-material texture array (a plain texture is an array with one layer).
[[vk::binding(0, 1)]] Sampler2DArray albedo;

// Every value a vertex passes on is worked out again for each triangle that is drawn (most of them a few pixels big, so that this is what
// costs, not what the pixels do with them): there are as few as can be. The light is two numbers (the ambient light's share and the sun's,
// which the pixel makes colors of), and the fog is worked out in the pixel from where it is.
struct VSOutput
{
    float4 pos : SV_Position;
    float2 fragLight;     // x: the ambient light's share of the surface (its occlusion), y: the sun's diffuse light's (zero: none)
    float3 fragTint;      // the vertex's color, which tints the tile: all of it, or where the tile is opaque (see tintedTexel)
    float2 fragTexCoord;
    nointerpolation uint fragLayerFlags; // the layer of the tile (7 bits), and the FLAG_ bits
    float3 fragShadowCoord; // xy: texture coordinates in the shadow map, z: depth in it
    float3 fragWorld;
    float clipDistance : SV_ClipDistance; // negative where a reflection cuts the geometry off: under the water's plane
};

static const uint LAYER_MASK = 127u;
static const uint FLAG_MIRROR = 256u;  // the top of water, which mirrors the sky
static const uint FLAG_GLOSS = 512u;   // the top of ice, which has a sheen of the sky
static const uint FLAG_CUTOUT = 1024u; // a plant, whose tile is left out where it is see-through
static const uint FLAG_UNLIT = 2048u;  // a surface without a normal: it is drawn at its own color
static const uint FLAG_UP = 4096u;     // a surface that faces up (snow lies on it)

[shader("vertex")]
VSOutput vertMain(VSInput input)
{
    float4 world = modelToWorld(float3(input.inPosition.xyz), input.inModelColumn0, input.inModelColumn1,
                                input.inModelColumn2, input.inModelColumn3);

    // Unpack the vertex: the color was stored as its square root, the texture coordinates as two 7-bit numbers in
    // eighths of a tile, the layer as a byte.
    float3 color = input.inColorLayer.rgb * input.inColorLayer.rgb;
    uint layer = uint(input.inColorLayer.a * 255.0 + 0.5);
    // The top bit of the layer says that the pixels of the tile that are under half opaque are left out (a plant).
    float cutout = (layer & 128u) != 0u ? 1.0 : 0.0;
    layer = layer & 127u;
    float2 texCoord = float2(input.inPosition.w & 127, (input.inPosition.w >> 7) & 127) * 0.125;

    // Lighting: ambient plus the sun's diffuse light, both dimmed by the baked occlusion. The normal is rotated
    // by the model matrix (fine for the rotations and translations used here). A surface without a normal is
    // unlit: it gets only its own color.
    float ambientShare = 1.0;
    float sunShare = 0.0;
    uint flags = cutout > 0.5 ? FLAG_CUTOUT : 0u;
    float3 shadowPosition = world.xyz;
    float3 normal = input.inLighting.xyz;
    if (dot(normal, normal) > 0.01)
    {
        float3 worldNormal = normalize(input.inModelColumn0.xyz * normal.x + input.inModelColumn1.xyz * normal.y +
                                       input.inModelColumn2.xyz * normal.z);
        // Bit 14 of the texture coordinates marks a surface that mirrors the sky (water); only its top does.
        flags |= ((input.inPosition.w >> 14) & 1) != 0 && worldNormal.z > 0.5 ? FLAG_MIRROR : 0u;
        // Bit 15 marks a surface with a sheen (ice); only its top has it.
        flags |= ((input.inPosition.w >> 15) & 1) != 0 && worldNormal.z > 0.5 ? FLAG_GLOSS : 0u;
        flags |= worldNormal.z > 0.5 ? FLAG_UP : 0u;
        float diffuse = max(dot(worldNormal, globals.sunDirection.xyz), 0.0);
        ambientShare = input.inLighting.w;
        sunShare = diffuse * input.inLighting.w;
        // Moving the point a little out of the surface before looking it up keeps it from shadowing itself.
        shadowPosition += worldNormal * globals.shadowParams.x;
    }
    else
    {
        flags |= FLAG_UNLIT;
    }

    float4 shadowClip = mul(globals.sunViewProj, float4(shadowPosition, 1.0));

    VSOutput output;
    output.pos = mul(globals.proj, mul(globals.view, world));
    output.fragLight = float2(ambientShare, sunShare);
    output.fragTint = color;
    output.fragTexCoord = texCoord;
    output.fragLayerFlags = layer | flags;
    output.fragShadowCoord = float3(shadowClip.xy * 0.5 + 0.5, shadowClip.z - globals.shadowParams.z);
    output.fragWorld = world.xyz;
    output.clipDistance = globals.mirrorClip.x > 0.5 ? world.z - globals.mirrorClip.y : 1.0;
    return output;
}

// Two random numbers from 0 to 1 for each whole-number position: hash21's work, once, for both.
float2 hash22(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

// valueNoise for two independent numbers at once, for the cost of one.
float2 valueNoise2(float2 p)
{
    float2 cell = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float2 a = hash22(cell);
    float2 b = hash22(cell + float2(1.0, 0.0));
    float2 c = hash22(cell + float2(0.0, 1.0));
    float2 d = hash22(cell + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// The direction the top of the water faces at a place: straight up, tipped a little by ripples that drift along, fewer of
// them the farther away it is (they would only shimmer). In blocky style the ripples are in little squares, a quarter of a
// block across, that each tip their own way, like the pixels of the world's textures.
float3 waterNormal(float3 world, float cameraDistance)
{
    float amount = globals.waterParams.y * 0.28 * (1.0 - smoothstep(40.0, 500.0, cameraDistance));
    if (amount <= 0.0)
    {
        return float3(0.0, 0.0, 1.0);
    }
    float time = globals.cloudParams.x;
    float2 place = world.xy;
    if (globals.skyParams.w > 0.5)
    {
        place = (floor(place * 4.0) + 0.5) * 0.25;
    }
    float2 a = place * 0.9 + float2(time * 0.35, time * 0.21);
    float2 b = place * 1.7 - float2(time * 0.27, -time * 0.40) + 11.3;
    float2 tilt = (valueNoise2(a) - 0.5) + 0.6 * (valueNoise2(b) - 0.5);
    return normalize(float3(tilt * (amount * 2.0), 1.0));
}

// The direction the water mirrors when it is seen along `viewDirection` (from the camera toward it).
float3 reflectedDirection(float3 viewDirection, float3 normal)
{
    float3 reflected = reflect(viewDirection, normal);
    // A ripple must not tip the mirror image below the horizon, where the water would be looking at itself.
    reflected.z = max(abs(reflected.z), 0.02);
    return normalize(reflected);
}

// Which of the frame's reflections of the terrain the water at a height shows, or -1 for none: the water on a slope (the shore of
// the far terrain) is close enough to its plane.
int mirrorPlaneAt(float height)
{
    int count = int(globals.mirrorParams.x + 0.5);
    for (int i = 0; i < 3; ++i)
    {
        if (i < count && abs(height - globals.mirrorHeights[i]) < 0.55)
        {
            return i;
        }
    }
    return -1;
}

// What the water mirrors where there is a reflection of the terrain: the picture of the world drawn from the other side of the
// plane, with its sky and its clouds. `pixel` is where the water is on the screen.
float3 terrainReflection(float2 pixel, int plane, float3 viewDirection, float3 normal)
{
    // The same place in the picture, mirrored left to right, and moved a little by the ripples.
    float2 uv = float2(1.0 - pixel.x * globals.mirrorParams.y, pixel.y * globals.mirrorParams.z);
    uv += float2(-normal.x, normal.y) * globals.mirrorParams.w;
    float4 picture = mirrorMap.SampleLevel(float3(uv, float(plane)), 0.0);
    // The sun and the moon are left out of the picture (they are brighter than one holds); they are added here, where nothing
    // in it (its alpha) is in front of them.
    return skyBodiesOver(picture.rgb, reflectedDirection(viewDirection, normal), 0.004, 3.0, 1.0 - picture.a);
}

// What ice mirrors where there is a reflection of the terrain: the same picture as the water's, but it comes blurred (frosted, and
// flat: there are no ripples to move it), an average of a few places round the one that is mirrored. `pixel` is where the ice is on
// the screen.
float3 frostedReflection(float2 pixel, int plane)
{
    static const float BLUR_PIXELS = 10.0;
    static const int TAPS = 8;
    float2 uv = float2(1.0 - pixel.x * globals.mirrorParams.y, pixel.y * globals.mirrorParams.z);
    float2 pixelSize = float2(globals.mirrorParams.y, globals.mirrorParams.z);
    float3 sum = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < TAPS; ++i)
    {
        // The taps lie on a spiral (each turned by the golden angle from the one before) that covers a disc evenly.
        float angle = float(i) * 2.39996;
        float radius = sqrt((float(i) + 0.5) / float(TAPS)) * BLUR_PIXELS;
        sum += mirrorMap.SampleLevel(float3(uv + float2(cos(angle), sin(angle)) * radius * pixelSize, float(plane)), 0.0).rgb;
    }
    return sum / float(TAPS);
}

// What the water mirrors when it is seen along `viewDirection` (from the camera toward it) and there is no reflection of the
// terrain for it: the sky in the mirrored direction, with the clouds over it.
float3 waterReflection(float3 world, float3 viewDirection, float3 normal)
{
    float3 reflected = reflectedDirection(viewDirection, normal);
    float3 color = skyColorAt(reflected, 0.004, 3.0);

    if (globals.cloudParams.w > 0.0)
    {
        // The clouds are sheets at fixed heights: where the mirrored ray crosses each is a place in that sheet's pattern.
        // They are seen from below, and the farthest (the highest) is laid down first.
        float3 cloudColor = cloudLightColor() * 0.72;
        for (int sheet = CLOUD_SHEETS - 1; sheet >= 0; --sheet)
        {
            float altitude = cloudSheetHeight(float(sheet));
            if (altitude <= world.z)
            {
                continue;
            }
            float2 crossing = world.xy + reflected.xy * ((altitude - world.z) / reflected.z);
            float cloud = cloudAlphaFromDensity(cloudDensityAt(crossing, float(sheet))) * cloudSheetOpacity(float(sheet));
            cloud *= 1.0 - smoothstep(globals.cloudMore.y, globals.cloudMore.z, distance(crossing, globals.cameraPosition.xy));
            color = lerp(color, cloudColor, cloud);
        }
    }
    return color;
}

// How much of the sun reaches a point, from 0 (in shadow) to 1: the average of a 3x3 block of shadow map
// comparisons, each of which the hardware already averages over four texels. Only the edges of shadows need all nine: the corners of
// the block are looked at first, and where they agree (all lit, or all in shadow: nearly everywhere) that is the answer.
float sunVisibility(float3 shadowCoord)
{
    if (globals.shadowParams.w < 0.5)
    {
        return 1.0;
    }
    // Outside the shadow map nothing is known, and nothing is shadowed: terrain far away, past where the map reaches,
    // is lit. (The margin keeps the blur below from reading past the edge.)
    float texel = globals.shadowParams.y;
    float margin = 2.0 * texel;
    if (shadowCoord.x < margin || shadowCoord.y < margin || shadowCoord.x > 1.0 - margin ||
        shadowCoord.y > 1.0 - margin || shadowCoord.z < 0.0 || shadowCoord.z > 1.0)
    {
        return 1.0;
    }
    if (globals.mirrorClip.x > 0.5)
    {
        // A reflection is blurry anyway: one comparison, which the hardware already averages over four texels, is enough.
        return shadowMap.SampleCmpLevelZero(shadowCoord.xy, shadowCoord.z);
    }
    float corners = shadowMap.SampleCmpLevelZero(shadowCoord.xy + float2(-texel, -texel), shadowCoord.z) +
                    shadowMap.SampleCmpLevelZero(shadowCoord.xy + float2(texel, -texel), shadowCoord.z) +
                    shadowMap.SampleCmpLevelZero(shadowCoord.xy + float2(-texel, texel), shadowCoord.z) +
                    shadowMap.SampleCmpLevelZero(shadowCoord.xy + float2(texel, texel), shadowCoord.z);
    if (corners > 3.99)
    {
        return 1.0;
    }
    if (corners < 0.01)
    {
        return 0.0;
    }
    float rest = shadowMap.SampleCmpLevelZero(shadowCoord.xy, shadowCoord.z) +
                 shadowMap.SampleCmpLevelZero(shadowCoord.xy + float2(-texel, 0.0), shadowCoord.z) +
                 shadowMap.SampleCmpLevelZero(shadowCoord.xy + float2(texel, 0.0), shadowCoord.z) +
                 shadowMap.SampleCmpLevelZero(shadowCoord.xy + float2(0.0, -texel), shadowCoord.z) +
                 shadowMap.SampleCmpLevelZero(shadowCoord.xy + float2(0.0, texel), shadowCoord.z);
    return (corners + rest) / 9.0;
}

// The tile's color at a pixel, tinted by the vertex's color. On an opaque surface the tile's alpha says how much of the tint the pixel
// takes: 1 all of it, 0 none (the dirt of a side of grass, which the color of the land does not color, next to the grass that it does).
// The alpha the tile has on a see-through surface is how see-through it is, and the tint takes all of it there.
float4 tintedTexel(float4 texel, float3 tint, bool opaque)
{
    float share = opaque ? texel.a : 1.0;
    return float4(texel.rgb * lerp(float3(1.0, 1.0, 1.0), tint, share), opaque ? 1.0 : texel.a);
}

float4 shadeFragment(VSOutput vertIn, bool opaque)
{
    uint flags = vertIn.fragLayerFlags;
    float4 texel = albedo.Sample(float3(vertIn.fragTexCoord, float(flags & LAYER_MASK)));
    if (opaque && (flags & FLAG_CUTOUT) != 0u && texel.a < 0.5)
    {
        discard; // (a plant, where its tile is see-through: before any of the lighting is worked out)
    }
    float3 light = (flags & FLAG_UNLIT) != 0u ? float3(1.0, 1.0, 1.0) : globals.ambientColor.rgb * vertIn.fragLight.x;
    float3 sunLight = globals.sunColor.rgb * vertIn.fragLight.y;
    if (sunLight.x + sunLight.y + sunLight.z > 0.0)
    {
        // The sun reaches the surface, less where the clouds between them take their share (their shadows, worked out here
        // and not at the corners, so that a big quad gets them sharp) and where the terrain in the way shadows it. A surface
        // turned away from the sun (or in the dark) has none of it to work out.
        float clouds = cloudSunTransmittance(vertIn.fragWorld, globals.sunDirection.xyz);
        if (clouds > 0.0)
        {
            light += sunLight * (clouds * sunVisibility(vertIn.fragShadowCoord));
        }
    }
    float4 color = tintedTexel(texel, vertIn.fragTint, opaque) * float4(light, 1.0);
    // Wet ground: darker (the water in it) on the tops and a little on the sides, and on flat ground (grass, dirt, sand, gravel, mud, podzol)
    // puddles in blocky patches that mirror the sky, with the rings of the drops falling into them. It builds up while it rains and dries when
    // it stops. Not on water, ice, plants, or what has no normal.
    if (opaque && globals.weatherSurface.x > 0.001 && (flags & (FLAG_MIRROR | FLAG_GLOSS | FLAG_CUTOUT | FLAG_UNLIT)) == 0u)
    {
        float wetLocal = weatherWetCover(vertIn.fragWorld.xy);
        if (wetLocal > 0.001)
        {
            bool up = (flags & FLAG_UP) != 0u;
            color.rgb *= 1.0 - wetLocal * (up ? 0.45 : 0.22);
            // (The layers of the flat ground: TILE_DIRT, TILE_GRASS_TOP, TILE_SAND, TILE_GRAVEL, TILE_MUD and TILE_PODZOL_TOP of Blocks.hpp, which
            // lists these too: keep them alike.)
            uint tile = flags & LAYER_MASK;
            if (up && wetLocal > 0.3 && (tile == 1u || tile == 2u || tile == 5u || tile == 16u || tile == 20u || tile == 21u))
            {
                float2 block = floor(vertIn.fragWorld.xy);
                float puddle = smoothstep(0.52, 0.57, valueNoise(block * 0.31 + float2(11.7, 3.3))) * smoothstep(0.3, 0.7, wetLocal);
                if (puddle > 0.001)
                {
                    float3 view = normalize(vertIn.fragWorld - globals.cameraPosition.xyz);
                    float fresnel = 0.05 + 0.95 * pow(1.0 - saturate(-view.z), 5.0);
                    float3 sky = skyGradient(normalize(float3(view.xy, max(abs(view.z), 0.02))));
                    // (Dark and dull seen from above, a mirror of the sky at a low angle.)
                    color.rgb = lerp(color.rgb, color.rgb * 0.5 + sky * 0.75 * fresnel, puddle * (0.45 + 0.5 * fresnel));
                    // The rings of the drops: a ring that grows from a random point of each little square and fades.
                    float2 scaled = vertIn.fragWorld.xy * 1.7;
                    float2 square = floor(scaled);
                    float phase = frac(hash21(square) + globals.cloudParams.x * (0.8 + 0.5 * hash21(square + 7.3)));
                    float ring = smoothstep(0.035, 0.0, abs(length(frac(scaled) - 0.5) - phase * 0.45)) * (1.0 - phase);
                    color.rgb += ring * puddle * globals.weatherSurface.y * 0.18;
                }
            }
        }
    }
    // Snow that has settled: on the tops of everything (and a little on the sides), block by block near the camera, and an even cover far
    // away, where the blocks are too small to tell apart. Not on water, ice, plants, or what has no normal.
    if (opaque && globals.weatherGrid.w > 0.001 && (flags & (FLAG_MIRROR | FLAG_GLOSS | FLAG_CUTOUT | FLAG_UNLIT)) == 0u)
    {
        float local = weatherSnowCover(vertIn.fragWorld.xy);
        if (local > 0.001)
        {
            float dist = distance(vertIn.fragWorld, globals.cameraPosition.xyz);
            float2 block = floor(vertIn.fragWorld.xy);
            float patch = hash21(block * 1.37 + float2(3.1, 7.7));
            float amount = 0.3 * local;
            if ((flags & FLAG_UP) != 0u)
            {
                float covered = saturate((local * 1.35 - patch) / 0.25);
                amount = lerp(covered, saturate(local * 1.1), smoothstep(90.0, 240.0, dist));
            }
            float grain = lerp(0.9, 1.05, saturate(dot(texel.rgb, float3(0.33, 0.33, 0.33)) * 1.5)) * (0.96 + 0.06 * patch);
            color.rgb = lerp(color.rgb, float3(0.93, 0.96, 1.0) * light * grain, amount * 0.94);
        }
    }
    if ((flags & FLAG_MIRROR) != 0u && globals.waterParams.z > 0.5)
    {
        // The top of the water: what it looks like is more and more the sky's mirror image the lower the angle it is seen
        // from (Fresnel), and where it is all mirror it is not see-through any more.
        float3 toSurface = vertIn.fragWorld - globals.cameraPosition.xyz;
        float cameraDistance = length(toSurface);
        float3 viewDirection = toSurface / max(cameraDistance, 1e-4);
        float3 normal = waterNormal(vertIn.fragWorld, cameraDistance);
        float facing = saturate(dot(-viewDirection, normal));
        float fresnel = globals.waterParams.x + (1.0 - globals.waterParams.x) * pow(1.0 - facing, 5.0);
        int plane = mirrorPlaneAt(vertIn.fragWorld.z);
        float3 reflection = plane >= 0 ? terrainReflection(vertIn.pos.xy, plane, viewDirection, normal)
                                       : waterReflection(vertIn.fragWorld, viewDirection, normal);
        color.rgb = lerp(color.rgb, reflection, fresnel);
        color.a = lerp(color.a, 1.0, fresnel);
    }
    else if ((flags & FLAG_GLOSS) != 0u && globals.waterParams.z > 0.5)
    {
        // The top of ice: a smooth surface that mirrors the world less than water does, and blurred, with no ripples: the terrain and
        // the sky as they are in a frosted mirror (where there is no reflection of the terrain, only the soft color of the sky). It
        // shows more of it the lower the angle it is seen from.
        float3 viewDirection = normalize(vertIn.fragWorld - globals.cameraPosition.xyz);
        float facing = saturate(-viewDirection.z);
        float base = globals.waterParams.x * 0.5;
        float sheen = base + (0.75 - base) * pow(1.0 - facing, 4.0);
        int plane = mirrorPlaneAt(vertIn.fragWorld.z);
        float3 reflected = normalize(float3(viewDirection.xy, max(abs(viewDirection.z), 0.02)));
        float3 reflection = plane >= 0 ? frostedReflection(vertIn.pos.xy, plane) : skyGradient(reflected);
        color.rgb = lerp(color.rgb, reflection, sheen);
        color.a = lerp(color.a, 1.0, sheen);
    }
    // The air between the camera and the surface: haze, mist and the shafts of light in it.
    if (globals.airParams.x > 0.5)
    {
        color.rgb = throughAir(color.rgb, globals.cameraPosition.xyz, vertIn.fragWorld, vertIn.pos.xy, true);
    }
    // Far terrain fades into the sky towards its edge, so that it never shows as a cut-off line. It depends on how far the point is from
    // the fog's center on the ground, not on how far from the camera it is; and it fades into the sky as it is in that direction (lit
    // orange toward a setting sun). Only the far terrain has any fog, so that is all that needs the sky's color.
    float fadeSpan = max(globals.fogParams.w - globals.fogParams.z, 1.0);
    float fade = saturate((distance(vertIn.fragWorld.xy, globals.fogParams.xy) - globals.fogParams.z) / fadeSpan);
    if (fade > 0.0)
    {
        float3 fogColor = skyGradient(normalize(vertIn.fragWorld - globals.cameraPosition.xyz));
        color.rgb = lerp(color.rgb, fogColor, fade * fade * (3.0 - 2.0 * fade));
    }
    return color;
}

// How much of a chunk is left at a place: 1 up to where the chunks start to dissolve into the far terrain, 0 where they are gone.
float chunkFade(float2 worldXY)
{
    return 1.0 - smoothstep(globals.fadeParams.z, globals.fadeParams.w, distance(worldXY, globals.fadeParams.xy));
}

// A number from 0 to 1 that is different for each pixel, in a pattern that blurs away (interleaved gradient noise).
float pixelNoise(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// The scene. (The alpha is not used: what it draws is opaque. In a reflection it is what the water takes for terrain and not sky.)
[shader("fragment")]
float4 fragMain(VSOutput vertIn) : SV_TARGET
{
    return shadeFragment(vertIn, true);
}

// The see-through surfaces of the chunks (water, glass): their alpha blends them into what is behind, so they fade out as the chunks
// dissolve into the far terrain.
[shader("fragment")]
float4 fragMainTranslucent(VSOutput vertIn) : SV_TARGET
{
    float4 color = shadeFragment(vertIn, false);
    color.a *= chunkFade(vertIn.fragWorld.xy);
    return color;
}

// The same for the chunks at the edge of the loaded world, drawn with alpha to coverage: the alpha is how many of a pixel's samples
// the chunk covers, and the rest keep what was drawn before it (the far terrain). The number of samples that it covers is the
// fade rounded up or down at random, a different way in each pixel, so that the dissolving is dithered and never in bands.
[shader("fragment")]
float4 fragMainFade(VSOutput vertIn) : SV_TARGET
{
    float4 color = shadeFragment(vertIn, true);
    float samples = globals.fadeMore.x;
    color.a = floor(chunkFade(vertIn.fragWorld.xy) * samples + pixelNoise(vertIn.pos.xy)) / samples;
    return color;
}
