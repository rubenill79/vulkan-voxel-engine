// The scene as the camera sees it: lit, textured, shadowed geometry. Used by the opaque and the translucent
// pipelines (the translucent one only differs in how the result is blended).
#include "common.slang"

// Set 0 binding 3: the reflections of the terrain in the water, a layer for each mirror: what the world looks like from the
// other side of the water's plane, at half the screen's size or so, mirrored left to right (see MirrorView). Alpha is 0 where
// there is only sky.
[[vk::binding(3, 0)]] Sampler2DArray mirrorMap;

// Set 1: per-material texture array (a plain texture is an array with one layer), and the numbers about the surface of each of its layers: the x and y of the
// normal (0 to 1 for -1 to 1, in the tile's own directions: right and up the picture), z: the roughness, w: the metalness.
[[vk::binding(0, 1)]] Sampler2DArray albedo;
[[vk::binding(1, 1)]] Sampler2DArray materialMap;

// Every value a vertex passes on is worked out again for each triangle that is drawn (most of them a few pixels big, so that this is what
// costs, not what the pixels do with them): there are as few as can be. The light is two numbers (the ambient light's share and the sun's,
// which the pixel makes colors of), and the fog is worked out in the pixel from where it is.
struct VSOutput
{
    float4 pos : SV_Position;
    float3 fragLight;     // x: the ambient light's share of the surface (its occlusion), y: the sun's diffuse light's (zero: none), z: how deep the water under the
                          // top of water is, in blocks (zero: not known)
    float3 fragTint;      // the vertex's color, which tints the tile: all of it, or where the tile is opaque (see tintedTexel)
    float2 fragTexCoord;
    nointerpolation uint fragLayerFlags; // the layer of the tile (7 bits), and the FLAG_ bits
    float3 fragShadowCoord; // xy: texture coordinates in the shadow map, z: depth in it
    float3 fragWorld;
    float clipDistance : SV_ClipDistance; // negative where a reflection cuts the geometry off: under the water's plane
};

static const uint LAYER_MASK = 127u;
static const uint FLAG_SUBMERGED = 128u; // a face that looks into water (the floor of a lake, the sea's): its tile is seen blurred and shaded block by block
static const uint FLAG_MIRROR = 256u;  // the top of water, which mirrors the sky
static const uint FLAG_GLOSS = 512u;   // the top of ice, which has a sheen of the sky
static const uint FLAG_CUTOUT = 1024u; // a plant, whose tile is left out where it is see-through
static const uint FLAG_UNLIT = 2048u;  // a surface without a normal: it is drawn at its own color
static const uint FLAG_UP = 4096u;     // a surface that faces up (snow lies on it)
// Whether the pipeline takes the light of the lamps into account (a specialization constant: the pipeline is made twice, and the renderer binds the one with the lamps
// in the frames that have some). The code of the lamps costs the shader registers, and so how many pixels it works on at a time, even where there are no lamps and the
// branch is never taken: left out of the pipeline, it costs nothing.
[[vk::constant_id(0)]] const bool LAMPS_ENABLED = false;

static const float MATERIAL_FADE_START = 90.0; // (blocks from the camera)
static const float MATERIAL_FADE_END = 150.0;
static const uint FACE_SHIFT = 13u;    // and 3 bits from here say which way the face looks: 2 * the axis (x, y, z) + 1 if it looks toward the larger numbers

// How far a plant's vertex is moved by the wind, in blocks: `height` is how far up the plant the vertex is (0 at the foot, which stays, 1 at the top), `place` where the
// plant stands. The wind is the clouds' (its direction, and how strong it is by its speed): a gust is a slow wave that travels with it, and each plant has a flutter of
// its own, so that a field does not move as one. The plant bends (the top moves most, by the square of the height) and does not stretch (it sinks as it leans).
float3 plantSway(float3 place, float height)
{
    float amount = globals.plantParams.x;
    if (amount <= 0.0 || height <= 0.0)
    {
        return float3(0.0, 0.0, 0.0);
    }
    float2 wind = globals.cloudLayout.zw;
    float speed = length(wind);
    float2 along = speed > 0.01 ? wind / speed : float2(1.0, 0.0);
    float2 across = float2(-along.y, along.x);
    float strong = saturate(speed / 30.0);
    float time = globals.cloudParams.x;
    float seed = hash21(floor(place.xy)) * 6.2831853;
    float gust = 0.5 + 0.5 * sin(dot(place.xy, along) * 0.2 - time * (0.8 + 1.6 * strong));
    float flutter = 0.65 * sin(time * (2.0 + 1.6 * strong) + seed) + 0.35 * sin(time * 3.7 + seed * 1.7 + dot(place.xy, float2(0.9, 0.6)));
    float lean = 0.08 + strong * (0.10 + 0.20 * gust);
    float shake = 0.04 + 0.07 * strong;
    float2 push = along * (lean + flutter * shake * 0.6) + across * (flutter * shake * 0.5);
    float bend = height * height * amount;
    return float3(push * bend, -0.5 * dot(push, push) * bend);
}

// How far a corner of foliage (leaves) is moved by the wind, in blocks, at a place: a smooth function of the place and the time and of nothing else, so that a corner that
// faces and chunks share moves as one and nothing opens between them (the mesher left the corners next to blocks that stay where they are: logs, ground). A slow gust
// that travels with the wind, leaning it along it, and a rustle of a few blocks' wavelength; the amount follows the wind's speed.
float3 foliageSway(float3 place)
{
    float amount = globals.plantParams.x;
    float2 wind = globals.cloudLayout.zw;
    float speed = length(wind);
    float2 along = speed > 0.01 ? wind / speed : float2(1.0, 0.0);
    float2 across = float2(-along.y, along.x);
    float strong = saturate(speed / 30.0);
    float time = globals.cloudParams.x;
    float gust = 0.5 + 0.5 * sin(dot(place.xy, along) * 0.1 - time * (0.7 + 1.3 * strong));
    float rustle = sin(dot(place.xy, along * 0.7 + across * 0.5) * 1.1 + place.z * 0.5 - time * (1.8 + 1.4 * strong));
    float rustleAcross = sin(dot(place.xy, across * 0.8 - along * 0.3) * 1.0 + place.z * 0.4 - time * (1.4 + 1.2 * strong) + 1.7);
    float lean = 0.05 + strong * (0.07 + 0.13 * gust);
    float shake = 0.02 + 0.05 * strong;
    float2 push = along * (lean + rustle * shake) + across * (rustleAcross * shake);
    return float3(push, 0.5 * shake * rustle) * amount;
}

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
    // Foliage that moves: a tile that the world says sways, and a normal that is a hair off its axis (the mesher's mark for a corner that is free: see emitQuad()). The far
    // terrain's slopes have such normals too, so the tile has to be one of the foliage's.
    bool swaying = false;
    if (globals.plantParams.x > 0.0)
    {
        float3 raw = input.inLighting.xyz;
        float off = abs(raw.x * raw.y) + abs(raw.y * raw.z) + abs(raw.x * raw.z);
        if (off > 0.003 && off < 0.05)
        {
            swaying = ((globals.swayTiles[layer >> 5u] >> (layer & 31u)) & 1u) != 0u;
        }
    }
    float2 texCoord = float2(input.inPosition.w & 127, (input.inPosition.w >> 7) & 127) * 0.125;
    if (cutout > 0.5)
    {
        // A plant: its picture's top is v = 0 and its foot v = 1, which says how far up the vertex is.
        world.xyz += plantSway(world.xyz, 1.0 - texCoord.y);
    }

    // Lighting: ambient plus the sun's diffuse light, both dimmed by the baked occlusion. The normal is rotated
    // by the model matrix (fine for the rotations and translations used here). A surface without a normal is
    // unlit: it gets only its own color.
    float ambientShare = 1.0;
    float sunShare = 0.0;
    uint flags = cutout > 0.5 ? FLAG_CUTOUT : 0u;
    // The sign of the occlusion byte (never negative as a light) says that the face looks into water.
    float occlusionByte = input.inLighting.w;
    if (occlusionByte < 0.0)
    {
        flags |= FLAG_SUBMERGED;
    }
    float3 shadowPosition = world.xyz;
    float3 normal = input.inLighting.xyz;
    // The top of the water of a chunk has how deep the water is under the corner (in eighths of a block) where the x of its normal would be, and y and z of 1 to say so:
    // its normal is straight up (the far terrain's water has a normal that is not 1 along two axes).
    float waterDepth = 0.0;
    if (normal.y > 0.95 && normal.z > 0.95)
    {
        waterDepth = normal.x * (127.0 / 8.0);
        normal = float3(0.0, 0.0, 1.0);
    }
    if (dot(normal, normal) > 0.01)
    {
        float3 worldNormal = normalize(input.inModelColumn0.xyz * normal.x + input.inModelColumn1.xyz * normal.y +
                                       input.inModelColumn2.xyz * normal.z);
        // Bit 14 of the texture coordinates marks a surface that mirrors the sky (water); only its top does.
        flags |= ((input.inPosition.w >> 14) & 1) != 0 && worldNormal.z > 0.5 ? FLAG_MIRROR : 0u;
        // Bit 15 marks a surface with a sheen (ice); only its top has it.
        flags |= ((input.inPosition.w >> 15) & 1) != 0 && worldNormal.z > 0.5 ? FLAG_GLOSS : 0u;
        flags |= worldNormal.z > 0.5 ? FLAG_UP : 0u;
        // The face looks along an axis: which one and which way (the pixel's normal and its normal map's directions come from it, and the ray to
        // the sun starts out of it). Only the surfaces that are lit as materials, and the traced shadows, need it.
        if (globals.materialParams.x > 0.5 || globals.rayTracingParams.x > 0.5 || globals.lightParams.x > 0.5)
        {
            float3 axes = abs(worldNormal);
            uint axis = (axes.x >= axes.y && axes.x >= axes.z) ? 0u : (axes.y >= axes.z ? 1u : 2u);
            float along = axis == 0u ? worldNormal.x : (axis == 1u ? worldNormal.y : worldNormal.z);
            flags |= (axis * 2u + (along > 0.0 ? 1u : 0u)) << FACE_SHIFT;
        }
        float diffuse = max(dot(worldNormal, globals.sunDirection.xyz), 0.0);
        ambientShare = abs(occlusionByte);
        sunShare = diffuse * ambientShare;
        // Moving the point a little out of the surface before looking it up keeps it from shadowing itself.
        shadowPosition += worldNormal * globals.shadowParams.x;
    }
    else
    {
        flags |= FLAG_UNLIT;
    }

    float4 shadowClip = mul(globals.sunViewProj, float4(shadowPosition, 1.0));

    VSOutput output;
    // Only the picture moves: the lighting, the shadows and the rays are worked out for the place the block is meshed at.
    float4 drawn = world;
    if (swaying)
    {
        drawn.xyz += foliageSway(world.xyz);
    }
    output.pos = mul(globals.proj, mul(globals.view, drawn));
    output.fragLight = float3(ambientShare, sunShare, waterDepth);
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

// The sea's swell: three long waves that the wind drives, crossing each other a little so that the crests are not straight lines. They run along the clouds' wind
// (`globals.cloudLayout.zw`), at the speed that deep water waves of their length have (a half of it: the world is blocks, not meters). `height` is from -1 to 1 and
// `slope` is how it changes along x and y per block, both for a wave of unit height: the caller says how high that is. The shorter the wave the nearer it fades out
// (what is far away is a few pixels across and would only shimmer). In blocky style it is in squares a quarter of a block across, like the ripples.
static const float SWELL_LENGTH[3] = { 21.0, 13.3, 8.7 };
static const float SWELL_TURN[3] = { 0.0, 0.8, -1.2 };   // (radians off the wind)
static const float SWELL_SHARE[3] = { 0.50, 0.32, 0.18 };

void swellAt(float2 place, float time, float cameraDistance, out float height, out float2 slope)
{
    float2 wind = globals.cloudLayout.zw;
    float speed = length(wind);
    float2 along = speed > 0.01 ? wind / speed : float2(1.0, 0.0);
    // The places the waves are worked out at are moved by a slow noise, a few blocks, so that their crests wander and cross at no regular angle: three straight waves
    // would make a lattice, a chessboard of the sea.
    place += (valueNoise2(place * 0.045 + along * (time * 0.05)) - 0.5) * 14.0;
    height = 0.0;
    slope = float2(0.0, 0.0);
    // The sea is not equally rough everywhere: patches a few dozen blocks across, that drift with the wind, where the waves are higher or lower.
    float patches = 0.45 + 1.1 * valueNoise(place * 0.04 + along * (time * 0.6));
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        float reach = 1500.0 / (1.0 + 1.5 * float(i));
        float fade = 1.0 - smoothstep(reach * 0.5, reach, cameraDistance);
        float k = 6.2831853 / SWELL_LENGTH[i];
        float c = 0.5 * sqrt(9.8 / k);
        float s = sin(SWELL_TURN[i]);
        float co = cos(SWELL_TURN[i]);
        float2 direction = float2(along.x * co - along.y * s, along.x * s + along.y * co);
        float phase = dot(direction, place) * k - k * c * time + 2.1 * float(i);
        float share = SWELL_SHARE[i] * fade * patches;
        height += share * sin(phase);
        slope += direction * (share * k * cos(phase));
    }
}

// How high the swell is, in blocks, for a unit of its height: a breeze makes ripples of it, a gale waves that tip the surface a good way.
float swellHeight()
{
    float strong = saturate(length(globals.cloudLayout.zw) / 30.0);
    return (0.10 + 0.42 * strong) * globals.waterDepth.w;
}

// How rough the sea's surface is at a place, from 0 (smooth: a still mirror) to 1 (rough: the wind has it): patches a few dozen blocks across that drift with the wind (the
// "cat's paws" that a breeze leaves on a calm sea), from three scales of noise so that no two are alike. It is the same at every place of the world.
float waterGust(float2 place, float time)
{
    float2 wind = globals.cloudLayout.zw;
    float speed = length(wind);
    float2 along = speed > 0.01 ? wind / speed : float2(1.0, 0.0);
    float2 moved = place + along * (time * 0.9);
    float broad = valueNoise(moved * 0.017 + 31.7);
    float middle = valueNoise(float2(moved.y, -moved.x) * 0.052 + 7.3);
    float small = valueNoise(moved * 0.15 - 19.0);
    return smoothstep(0.22, 0.78, 0.5 * broad + 0.35 * middle + 0.15 * small);
}

// How the water's tone differs at a place, from -1 (darker, bluer, and more of the sky in it) to 1 (lighter, warmer, and less): slow patches of tens of blocks, and a
// mottling of a few that fades out with distance (it would shimmer).
float waterTone(float2 place, float time, float cameraDistance)
{
    float2 wind = globals.cloudLayout.zw;
    float speed = length(wind);
    float2 along = speed > 0.01 ? wind / speed : float2(1.0, 0.0);
    float2 moved = place + along * (time * 0.3);
    float broad = valueNoise(moved * 0.011 + 91.0);
    float middle = valueNoise(float2(-moved.y, moved.x) * 0.043 - 12.0);
    float small = valueNoise(place * 0.85 + float2(time * 0.05, -time * 0.03));
    float smallShare = 1.0 - smoothstep(40.0, 260.0, cameraDistance);
    float patches = (0.62 * broad + 0.38 * middle - 0.5) * 3.4;
    return clamp(patches + (small - 0.5) * 1.1 * smallShare, -1.0, 1.0);
}

// The direction the top of the water faces at a place: straight up, tipped a little by ripples that drift along, fewer of
// them the farther away it is (they would only shimmer), and by the swell. In blocky style the ripples are in little squares, a
// quarter of a block across, that each tip their own way, like the pixels of the world's textures.
float3 waterNormal(float3 world, float cameraDistance, float gust)
{
    float amount = globals.waterParams.y * 0.28 * (1.0 - smoothstep(40.0, 500.0, cameraDistance));
    float time = globals.cloudParams.x;
    float2 tilt = float2(0.0, 0.0);
    float variety = globals.waterMore.x;
    if (amount > 0.0)
    {
        float2 place = world.xy;
        if (globals.skyParams.w > 0.5)
        {
            place = (floor(place * 4.0) + 0.5) * 0.25;
        }
        float2 a = place * 0.9 + float2(time * 0.35, time * 0.21);
        float2 b = place * 1.7 - float2(time * 0.27, -time * 0.40) + 11.3;
        tilt = ((valueNoise2(a) - 0.5) + 0.6 * (valueNoise2(b) - 0.5)) * (amount * 2.0);
        if (variety > 0.0)
        {
            // The rough patches have ripples of their own, finer than the others, a glitter in the sun and the sky; the smooth ones are a still mirror.
            float2 c = place * 3.7 + float2(time * 0.55, -time * 0.31) + 23.1;
            float2 d = place * 8.3 + float2(-time * 0.72, time * 0.47) + 3.3;
            float2 fine = (valueNoise2(c) - 0.5) + 0.5 * (valueNoise2(d) - 0.5);
            float fineFade = 1.0 - smoothstep(30.0, 170.0, cameraDistance);
            tilt *= lerp(1.0, 0.3 + 1.5 * gust, variety);
            tilt += fine * (amount * 1.8 * variety * gust * gust * fineFade);
        }
    }
    if (globals.waterDepth.w > 0.0)
    {
        float height;
        float2 slope;
        swellAt(world.xy, time, cameraDistance, height, slope);
        tilt -= slope * (swellHeight() * lerp(1.0, 0.55 + 0.9 * gust, variety));
    }
    if (dot(tilt, tilt) <= 0.0)
    {
        return float3(0.0, 0.0, 1.0);
    }
    return normalize(float3(tilt, 1.0));
}

// One net of caustics: the places where the two nearest of a scatter of moving points are as far from a place as each other (a Voronoi net: bright thin lines around
// dark cells, as the light that a rippled surface focuses on a floor looks), from 0 to 1. `place` is in blocks; the cells are about a block across.
float causticNet(float2 place, float time)
{
    float2 q = place * 0.9;
    float2 cell = floor(q);
    float nearest = 9.0;
    float second = 9.0;
    [unroll]
    for (int j = -1; j <= 1; ++j)
    {
        [unroll]
        for (int i = -1; i <= 1; ++i)
        {
            float2 corner = cell + float2(float(i), float(j));
            float2 hashed = hash22(corner);
            float2 drift = 0.5 + 0.5 * sin(time * float2(0.9, 0.8) + 6.2831853 * hashed);
            float d = distance(corner + drift, q);
            if (d < nearest)
            {
                second = nearest;
                nearest = d;
            }
            else if (d < second)
            {
                second = d;
            }
        }
    }
    float line = saturate(1.0 - (second - nearest) * 3.2);
    return line * line;
}

// The light that the ripples of the surface focus on the floor under shallow water, from 0 to 1: two nets drifting in different ways, so that where lines cross it is
// brightest. `place` is on the floor, in blocks. In blocky style it is in squares of an eighth of a block (the world's own tiles are a sixteenth).
float causticLines(float2 place, float time)
{
    if (globals.skyParams.w > 0.5)
    {
        place = (floor(place * 8.0) + 0.5) * 0.125;
    }
    float a = causticNet(place + float2(time * 0.25, time * 0.15), time);
    float b = causticNet(place * 0.62 + float2(17.0 - time * 0.2, 5.0 + time * 0.3), time * 1.2 + 3.0);
    // The light is not the same over the whole floor: the swell focuses it in patches a few dozen blocks across that drift (and some of the floor has none), so the net does
    // not repeat across a sea as a pattern of one size.
    float patches = smoothstep(0.3, 0.7, valueNoise(place * 0.03 + float2(time * 0.05, -time * 0.035) + 7.7));
    float lines = saturate(0.55 * a + 0.55 * b + 0.9 * a * b);
    return lines * (0.12 + 0.88 * patches);
}

// How much foam lies on the water at a place, from 0 to 1, where the water is `depth` blocks deep: along the shores, in patches that come and go with the swell.
float shoreFoam(float2 place, float depth, float time)
{
    float edge = 1.0 - smoothstep(0.12, 1.15, depth);
    if (edge <= 0.0)
    {
        return 0.0;
    }
    if (globals.skyParams.w > 0.5)
    {
        place = (floor(place * 4.0) + 0.5) * 0.25;
    }
    float slow = valueNoise(place * 1.7 + float2(time * 0.33, -time * 0.21));
    float fine = valueNoise(place * 4.3 - float2(time * 0.47, time * 0.29) + 7.7);
    float swell = 0.6 + 0.4 * sin(time * 1.5 + slow * 9.0);
    float patch = 0.6 * slow + 0.4 * fine;
    return saturate((edge * 1.3 - (1.0 - patch) * 0.9) * 4.0) * swell;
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

// The tile's color at a pixel, tinted by the vertex's color. On an opaque surface the tile's alpha says how much of the tint the pixel
// takes: 1 all of it, 0 none (the dirt of a side of grass, which the color of the land does not color, next to the grass that it does).
// The alpha the tile has on a see-through surface is how see-through it is, and the tint takes all of it there.
float4 tintedTexel(float4 texel, float3 tint, bool opaque)
{
    float share = opaque ? texel.a : 1.0;
    return float4(texel.rgb * lerp(float3(1.0, 1.0, 1.0), tint, share), opaque ? 1.0 : texel.a);
}

#ifdef RAY_TRACING
// ---- Reflections by rays. A ray from the water goes to what it mirrors; what it hits is shaded here as the world is, from the triangle's own data (the vertices are
// read through their addresses: see RtInstance), and what it does not hit shows the sky. ----

struct TracedSurface
{
    bool found;
    float3 color;    // lit, as the world is (before the air)
    float3 position;
    float distance;
};

// The byte `index` (0 to 3) of a number, as a signed one.
int signedByte(uint packed, uint index)
{
    return int(packed << (24u - 8u * index)) >> 24;
}

float3 unpackColor(uint packed)
{
    return float3(float(packed & 255u), float((packed >> 8u) & 255u), float((packed >> 16u) & 255u)) * (1.0 / 255.0);
}

// What the nearest surface along a ray is, as the world's own shader would show it: a chunk's face by its tile, tint and baked occlusion; a model by its average color.
TracedSurface traceSurface(float3 origin, float3 direction, float reach)
{
    TracedSurface result;
    result.found = false;
    result.color = float3(0.0, 0.0, 0.0);
    result.position = origin;
    result.distance = reach;

    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = reach;
    query.TraceRayInline(sceneTlas, RAY_FLAG_NONE, 0x02, ray);
    while (query.Proceed())
    {
    }
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
        return result;
    }

    float t = query.CommittedRayT();
    float2 barycentrics = query.CommittedTriangleBarycentrics();
    float3 weights = float3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
    RtInstance instance = rtInstances[query.CommittedInstanceID()];
    uint triangle = query.CommittedPrimitiveIndex();
    Ptr<uint> indices = (Ptr<uint>)(instance.indices);
    uint3 corner = uint3(indices[triangle * 3u], indices[triangle * 3u + 1u], indices[triangle * 3u + 2u]);

    float3 position = origin + direction * t;
    float3 albedoColor = float3(0.5, 0.5, 0.5);
    float3 normal = float3(0.0, 0.0, 0.0);
    float occlusion = 1.0;
    if (instance.kind == 1u)
    {
        // A chunk's face: the pool's 16-byte vertex (positions, then the packed texture coordinates; the normal and the occlusion; the tint and the tile).
        Ptr<uint4> vertices = (Ptr<uint4>)(instance.vertices);
        uint4 a = vertices[corner.x];
        uint4 b = vertices[corner.y];
        uint4 c = vertices[corner.z];
        float2 uvA = float2(float((a.y >> 16u) & 127u), float((a.y >> 23u) & 127u)) * 0.125;
        float2 uvB = float2(float((b.y >> 16u) & 127u), float((b.y >> 23u) & 127u)) * 0.125;
        float2 uvC = float2(float((c.y >> 16u) & 127u), float((c.y >> 23u) & 127u)) * 0.125;
        float2 uv = uvA * weights.x + uvB * weights.y + uvC * weights.z;
        float3 tintA = unpackColor(a.w);
        float3 tintB = unpackColor(b.w);
        float3 tintC = unpackColor(c.w);
        float3 tint = (tintA * tintA) * weights.x + (tintB * tintB) * weights.y + (tintC * tintC) * weights.z;
        // (The farther the surface, the coarser the tile is looked at: the reflection is small and rippled.)
        float lod = clamp(log2(max(0.02 * (t + distance(origin, globals.cameraPosition.xyz)), 1.0)), 0.0, 4.0);
        float4 texel = albedo.SampleLevel(float3(uv, float((a.w >> 24u) & 127u)), lod);
        albedoColor = tintedTexel(texel, tint, true).rgb;
        normal = float3(float(signedByte(a.z, 0u)), float(signedByte(a.z, 1u)), float(signedByte(a.z, 2u))) * (1.0 / 127.0);
        occlusion = (abs(float(signedByte(a.z, 3u))) * weights.x + abs(float(signedByte(b.z, 3u))) * weights.y + abs(float(signedByte(c.z, 3u))) * weights.z) * (1.0 / 127.0);
    }
    else
    {
        // A model: its average color, lit by its own normals (eight floats a vertex: position, normal, texture coordinates).
        Ptr<float> vertices = (Ptr<float>)(instance.vertices);
        float3 nA = float3(vertices[corner.x * 8u + 3u], vertices[corner.x * 8u + 4u], vertices[corner.x * 8u + 5u]);
        float3 nB = float3(vertices[corner.y * 8u + 3u], vertices[corner.y * 8u + 4u], vertices[corner.y * 8u + 5u]);
        float3 nC = float3(vertices[corner.z * 8u + 3u], vertices[corner.z * 8u + 4u], vertices[corner.z * 8u + 5u]);
        float3 local = nA * weights.x + nB * weights.y + nC * weights.z;
        float3x4 toWorld = query.CommittedObjectToWorld3x4();
        normal = float3(dot(toWorld[0].xyz, local), dot(toWorld[1].xyz, local), dot(toWorld[2].xyz, local));
        albedoColor = float3(instance.tintR, instance.tintG, instance.tintB);
    }
    // (A face without a normal faces the ray; one that faces away from it is seen from behind.)
    normal = dot(normal, normal) > 0.01 ? normalize(normal) : -direction;
    if (dot(normal, direction) > 0.0)
    {
        normal = -normal;
    }

    // The light: the ambient light, and the sun where the clouds and a ray to it let it through (close by; far away it is taken to get through).
    float3 toSun = globals.sunDirection.xyz;
    float diffuse = saturate(dot(normal, toSun));
    float sunAmount = 0.0;
    if (diffuse > 0.0)
    {
        sunAmount = cloudSunTransmittance(position, toSun);
        if (sunAmount > 0.0 && t < 160.0)
        {
            // (With the shadows read from a map, the faces here are shadow casters too: see RT_MASK_SHADOW.)
            sunAmount *= rayBlocked(position + normal * 0.03, toSun, globals.rayTracingParams.w) ? 0.0 : 1.0;
        }
    }
    float3 light = globals.ambientColor.rgb * occlusion + globals.sunColor.rgb * (diffuse * occlusion * sunAmount);
    result.found = true;
    result.color = albedoColor * light;
    result.position = position;
    result.distance = t;
    return result;
}

// What the top of the water, or of ice, mirrors when it looks along `reflected`: the surface the ray finds, in the air between (haze), fading into the sky toward the end
// of the ray's reach (where the structure ends); the sky and the clouds where it finds nothing.
float3 tracedMirror(float3 world, float3 viewDirection, float3 normal, float3 reflected, float2 pixel)
{
    float reach = globals.rayTracingMore.y;
    TracedSurface surface = traceSurface(world + float3(0.0, 0.0, 0.02), reflected, reach);
    if (!surface.found)
    {
        return waterReflection(world, viewDirection, normal);
    }
    float3 color = surface.color;
    if (globals.airParams.x > 0.5)
    {
        color = throughAir(color, globals.cameraPosition.xyz, surface.position, pixel, false);
    }
    float fade = smoothstep(0.6 * reach, reach, surface.distance);
    if (fade > 0.0)
    {
        color = lerp(color, waterReflection(world, viewDirection, normal), fade);
    }
    return color;
}
#endif

// The direction a face looks in, from the three bits of the flags.
float3 faceNormal(uint face)
{
    float sign = (face & 1u) != 0u ? 1.0 : -1.0;
    uint axis = face >> 1u;
    return axis == 0u ? float3(sign, 0.0, 0.0) : (axis == 1u ? float3(0.0, sign, 0.0) : float3(0.0, 0.0, sign));
}

float4 shadeFragment(VSOutput vertIn, bool opaque)
{
    uint flags = vertIn.fragLayerFlags;
    bool submerged = (flags & FLAG_SUBMERGED) != 0u;
    // The floor and walls under water are read two levels and a half coarser (the dark rim of each tile, which makes a grid of the sea floor, and the grain that repeats in
    // every block, are what is smoothed away: water is not a window on a sharp floor), and each block has a shade of its own (the same tile in every block would be a chessboard).
    float4 texel = albedo.SampleBias(float3(vertIn.fragTexCoord, float(flags & LAYER_MASK)), submerged ? 2.5 : 0.0);
    if (submerged)
    {
        float2 block = floor(vertIn.fragWorld.xy) + floor(vertIn.fragWorld.z + 0.5) * 17.0;
        texel.rgb *= 0.9 + 0.2 * hash21(block * 0.731 + float2(5.3, 1.9));
        // The floor is not the same everywhere either: patches of a few dozen blocks that are lighter and warmer (sand) or darker and greener (weed and mud), and a finer
        // mottling, so that the sea bed seen through shallow water is not one even color.
        float2 bedPlace = vertIn.fragWorld.xy + vertIn.fragWorld.z * float2(3.1, 1.7);
        float bed = valueNoise(bedPlace * 0.048 + 5.0);
        float bedFine = valueNoise(bedPlace * 0.19 - 8.0);
        texel.rgb *= lerp(float3(1.0, 1.0, 1.0), lerp(float3(1.12, 1.05, 0.84), float3(0.8, 0.96, 0.9), bed) * (0.86 + 0.28 * bedFine), globals.waterMore.x);
    }
    if (opaque && (flags & FLAG_CUTOUT) != 0u && texel.a < 0.5)
    {
        discard; // (a plant, where its tile is see-through: before any of the lighting is worked out)
    }
    // The surfaces that have a material: the opaque ones that have a normal and are not water, ice or a plant, not seen in the water's mirror (where
    // they are blurred and far smaller than the picture they are in). Their light is worked out from the roughness and the metalness of the tile.
    bool shaded = (flags & (FLAG_MIRROR | FLAG_GLOSS | FLAG_CUTOUT | FLAG_UNLIT | FLAG_SUBMERGED)) == 0u;
    // Far away the relief of a tile is far smaller than a pixel and only sparkles: the material fades out between MATERIAL_FADE_START and MATERIAL_FADE_END.
    float materialShare = 1.0 - smoothstep(MATERIAL_FADE_START, MATERIAL_FADE_END, distance(vertIn.fragWorld, globals.cameraPosition.xyz));
    bool material = opaque && shaded && globals.materialParams.x > 0.5 && globals.mirrorClip.x < 0.5 && materialShare > 0.0;
    float wetLocal = (opaque && shaded && globals.weatherSurface.x > 0.001) ? weatherWetCover(vertIn.fragWorld.xy) : 0.0;
    float3 light = (flags & FLAG_UNLIT) != 0u ? float3(1.0, 1.0, 1.0) : globals.ambientColor.rgb * vertIn.fragLight.x;
    float3 lightFlat = light; // (with the sun's diffuse light added: what the surface is lit by as a flat color)
    float3 sunLight = globals.sunColor.rgb * vertIn.fragLight.y;
    float sunAmount = 0.0;
    if (sunLight.x + sunLight.y + sunLight.z > 0.0)
    {
        // The sun reaches the surface, less where the clouds between them take their share (their shadows, worked out here
        // and not at the corners, so that a big quad gets them sharp) and where the terrain in the way shadows it. A surface
        // turned away from the sun (or in the dark) has none of it to work out.
        float clouds = cloudSunTransmittance(vertIn.fragWorld, globals.sunDirection.xyz);
        if (clouds > 0.0)
        {
#ifdef RAY_TRACING
            sunAmount = clouds * (globals.rayTracingParams.x > 0.5 ? tracedSunVisibility(vertIn.fragWorld, faceNormal((flags >> FACE_SHIFT) & 7u), vertIn.pos.xy)
                                                                   : sunVisibility(vertIn.fragShadowCoord));
#else
            sunAmount = clouds * sunVisibility(vertIn.fragShadowCoord);
#endif
            lightFlat += sunLight * sunAmount;
        }
    }
    // The lamps' light on a surface that is lit as a flat color (the ones lit as materials take it below, with their shine).
    if (LAMPS_ENABLED && opaque && shaded && !material && globals.lightParams.x > 0.5)
    {
        float3 faceN = faceNormal((flags >> FACE_SHIFT) & 7u);
        float3 lampDiffuse;
        float3 lampSpecular;
        lampLight(vertIn.fragWorld, faceN, faceN, float3(0.0, 0.0, 1.0), float3(0.04, 0.04, 0.04), 0.0, false, lampDiffuse, lampSpecular);
        lightFlat += lampDiffuse * vertIn.fragLight.x;
    }
    float4 base = tintedTexel(texel, vertIn.fragTint, opaque);
    float4 color = base * float4(material ? light : lightFlat, 1.0);
    // What the surface mirrors of the sun and the sky (added after the wet and the snow, which take it into account).
    float3 specular = float3(0.0, 0.0, 0.0);
    float specularShare = 1.0;
    if (material)
    {
        float4 numbers = materialMap.Sample(float3(vertIn.fragTexCoord, float(flags & LAYER_MASK)));
        float metallic = numbers.a;
        float roughness = numbers.z;
        float occlusion = vertIn.fragLight.x;
        // The normal: the face's, bent by the tile's normal map. The map's directions are right and up the picture, which the pixel's change of position
        // and of texture coordinates between neighbours give (as for a model).
        float3 geometric = faceNormal((flags >> FACE_SHIFT) & 7u);
        float3 N = geometric;
        float3 tangent;
        float3 bitangent;
        if (normalMapFrame(vertIn.fragWorld, vertIn.fragTexCoord, geometric, tangent, bitangent))
        {
            float2 slope = numbers.xy * 2.0 - 1.0;
            float3 bent = float3(slope, sqrt(saturate(1.0 - dot(slope, slope))));
            N = normalize(tangent * bent.x + bitangent * bent.y + geometric * bent.z);
        }
        // Wet ground is smooth: the sun glints in it and the sky is in it (the darkening and the puddles are below).
        roughness = lerp(roughness, 0.12, saturate(wetLocal * (((flags & FLAG_UP) != 0u) ? 0.95 : 0.4)));
        roughness = max(roughness, 0.12); // (a rough surface does not sparkle: the relief of a tile is a texel wide, far finer than the pixels)

        float3 V = normalize(globals.cameraPosition.xyz - vertIn.fragWorld);
        float NdotV = max(dot(N, V), 1e-3);
        float3 f0 = lerp(float3(0.04, 0.04, 0.04), base.rgb, metallic);
        float3 diffuseColor = base.rgb * (1.0 - metallic);
        // A tile seen from far away (its texels smaller than a pixel) has a relief that only sparkles: the smaller the texels are, the rougher it is taken to be
        // (the picture's detail level says how small they are, which costs less than the normal's change from pixel to pixel).
        float a2 = saturate(roughness * roughness * roughness * roughness + 0.18 * saturate(0.5 * materialMap.CalculateLevelOfDetail(vertIn.fragTexCoord)));

        // The sun: diffuse and shine, where the sun reaches (the face has to look toward it, which the corners worked out: they have it as fragLight.y).
        float3 toSun = globals.sunDirection.xyz;
        float NdotL = vertIn.fragLight.y > 0.0 ? saturate(dot(N, toSun)) : 0.0;
        float3 sun = globals.sunColor.rgb * (NdotL * occlusion * sunAmount);
        float3 sunDiffuseShare = float3(1.0, 1.0, 1.0);
        if (NdotL * sunAmount > 0.0)
        {
            float3 H = normalize(V + toSun);
            float NdotH = saturate(dot(N, H));
            float VdotH = saturate(dot(V, H));
            float3 F = fresnelSchlick(f0, VdotH);
            specular += F * (distributionGGX(NdotH, a2) * visibilitySmith(NdotL, NdotV, a2) * PI) * sun;
            sunDiffuseShare = 1.0 - F; // (the share that is mirrored is not also scattered)
        }
        // The sky and the ground, mirrored more the smoother and the more slanted the surface is; the rest of the light that reaches the surface is scattered.
        float3 reflectance = environmentBrdf(f0, roughness, NdotV);
        specular += environmentAt(reflect(-V, N), roughness) * reflectance * occlusion;
        // The ambient light is the sky's from above, the horizon's from the side and the ground's from below (skyAmbient()), where the flat color has the same everywhere.
        float3 ambient = skyAmbient(N) * occlusion;
        // The lamps: their light scattered, and thrown back to the eye.
        float3 lampDiffuse = float3(0.0, 0.0, 0.0);
        if (LAMPS_ENABLED && globals.lightParams.x > 0.5)
        {
            float3 lampSpecular;
            lampLight(vertIn.fragWorld, N, geometric, V, f0, a2, true, lampDiffuse, lampSpecular);
            lampDiffuse *= occlusion;
            specular += lampSpecular * occlusion;
        }
        // (In the band where it fades out, the flat color it was before is mixed in.)
        color.rgb = lerp(base.rgb * (lightFlat + lampDiffuse), diffuseColor * (ambient * (1.0 - reflectance) + sun * sunDiffuseShare + lampDiffuse), materialShare);
        specular *= materialShare;
    }
    // Wet ground: darker (the water in it) on the tops and a little on the sides, and on flat ground (grass, dirt, sand, gravel, mud, podzol)
    // puddles in blocky patches that mirror the sky, with the rings of the drops falling into them. It builds up while it rains and dries when
    // it stops. Not on water, ice, plants, or what has no normal.
    if (opaque && globals.weatherSurface.x > 0.001 && (flags & (FLAG_MIRROR | FLAG_GLOSS | FLAG_CUTOUT | FLAG_UNLIT)) == 0u)
    {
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
            color.rgb = lerp(color.rgb, float3(0.93, 0.96, 1.0) * lightFlat * grain, amount * 0.94);
            specularShare = 1.0 - amount * 0.94; // (snow is a matte white: what shone through it does not)
        }
    }
    color.rgb += specular * specularShare;
    if (material)
    {
        color.rgb = softClip(color.rgb); // (what is brighter than the screen shows is brought down toward white, not cut off)
    }
    float waterVariety = globals.waterMore.x;
    float waterToneHere = 0.0;
    float waterGustHere = 1.0;
    if ((flags & FLAG_MIRROR) != 0u && waterVariety > 0.0)
    {
        // How rough the surface is here (its ripples and its caps, below), and patches where the water is lighter and warmer or darker and bluer (the other part of its variation,
        // also in the Fresnel mix below: how much sky shows there). The far terrain's water has them too.
        float toneDistance = length(vertIn.fragWorld - globals.cameraPosition.xyz);
        float fade = 1.0 - smoothstep(700.0, 2000.0, toneDistance);
        waterGustHere = waterGust(vertIn.fragWorld.xy, globals.cloudParams.x);
        waterToneHere = waterTone(vertIn.fragWorld.xy, globals.cloudParams.x, toneDistance) * fade * waterVariety;
        color.rgb *= (1.0 + 0.22 * waterToneHere) * float3(1.0 + 0.10 * waterToneHere, 1.0 + 0.02 * waterToneHere, 1.0 - 0.16 * waterToneHere);
    }
    if ((flags & FLAG_MIRROR) != 0u && !opaque && (globals.waterDepth.x > 0.0 || globals.waterDepth.y > 0.0 || globals.waterDepth.z > 0.0))
    {
        // The depth of the water (the corners of the mesh have how deep it is under them): where it is a block or two it is clear and the bottom shows through it, and
        // the deeper it is the less light comes back through it: it is more of a surface, and darker and bluer (red goes first), as much as all of it at ten blocks or so.
        float depth = vertIn.fragLight.z;
        float time = globals.cloudParams.x;
        if (depth > 0.0 && depth < 3.0 && globals.waterDepth.w > 0.0)
        {
            // The swell raises and lowers the surface over the shore: the shallows, and the foam on them, lap in and out with it.
            float lap;
            float2 lapSlope;
            swellAt(vertIn.fragWorld.xy, time, length(vertIn.fragWorld - globals.cameraPosition.xyz), lap, lapSlope);
            depth = max(depth + lap * swellHeight() * 0.6, 0.02);
        }
        // (where the water is clearer the bottom shows more, and where it is murkier less: the tone's patches are that too)
        float shadeDepth = depth > 0.0 ? depth * (1.0 - 0.5 * waterToneHere) : depth;
        float gone = 1.0 - exp(-shadeDepth * 0.34);
        float strength = globals.waterDepth.x;
        float ripple = min(color.a / 0.62, 1.25); // (the tile's lighter ripples are a little more of a surface)
        color.a = lerp(color.a, min(lerp(0.22, 0.95, gone) * ripple, 1.0), strength);
        color.rgb *= lerp(float3(1.0, 1.0, 1.0), float3(0.24, 0.44, 0.74), gone * strength);
        // The sun's light focused on the floor by the ripples. It is added to this layer, at the place the floor is seen through the water (the view's ray, bent toward
        // the vertical as it goes in, goes down `depth` blocks), in the share the layer lets the floor show (what is added here reaches the picture times the alpha).
        float causticsAmount = globals.waterDepth.y;
        if (causticsAmount > 0.0 && sunAmount > 0.0 && depth > 0.0 && depth < 12.0)
        {
            float3 toSurface = vertIn.fragWorld - globals.cameraPosition.xyz;
            float2 slant = clamp(toSurface.xy / max(abs(toSurface.z), 0.05) * 0.75, float2(-3.0, -3.0), float2(3.0, 3.0));
            float lines = causticLines(vertIn.fragWorld.xy + slant * depth, time);
            // (a net of cells a block across is a few pixels a cell beyond some tens of blocks: it fades out there, and only sparkles)
            lines *= 1.0 - smoothstep(25.0, 130.0, length(toSurface));
            // (the light on the floor goes the way down that the sun's light goes: the deeper, the more the water takes of it)
            float reaches = exp(-depth * 0.22);
            float3 focused = sunLight * (sunAmount * lines * reaches * causticsAmount * 3.0);
            color.rgb += focused * 0.6 * ((1.0 - color.a) / max(color.a, 0.15));
        }
        // Foam, along the shores.
        float foamAmount = globals.waterDepth.z;
        if (foamAmount > 0.0)
        {
            float foam = shoreFoam(vertIn.fragWorld.xy, depth, time) * foamAmount;
            if (foam > 0.0)
            {
                color.rgb = lerp(color.rgb, float3(0.94, 0.97, 1.0) * lightFlat, foam * 0.85);
                color.a = lerp(color.a, 1.0, foam * 0.9);
            }
        }
    }
    if ((flags & FLAG_MIRROR) != 0u && globals.waterParams.z > 0.5)
    {
        // The top of the water: what it looks like is more and more the sky's mirror image the lower the angle it is seen
        // from (Fresnel), and where it is all mirror it is not see-through any more.
        float3 toSurface = vertIn.fragWorld - globals.cameraPosition.xyz;
        float cameraDistance = length(toSurface);
        float3 viewDirection = toSurface / max(cameraDistance, 1e-4);
        float3 normal = waterNormal(vertIn.fragWorld, cameraDistance, waterGustHere);
        float facing = saturate(dot(-viewDirection, normal));
        float fresnel = globals.waterParams.x + (1.0 - globals.waterParams.x) * pow(1.0 - facing, 5.0);
        fresnel = saturate(fresnel * (1.0 - 0.28 * waterToneHere));
        float3 reflection;
#ifdef RAY_TRACING
        if (globals.rayTracingMore.x > 0.5)
        {
            reflection = tracedMirror(vertIn.fragWorld, viewDirection, normal, reflectedDirection(viewDirection, normal), vertIn.pos.xy);
        }
        else
#endif
        {
            int plane = mirrorPlaneAt(vertIn.fragWorld.z);
            reflection = plane >= 0 ? terrainReflection(vertIn.pos.xy, plane, viewDirection, normal) : waterReflection(vertIn.fragWorld, viewDirection, normal);
        }
        color.rgb = lerp(color.rgb, reflection, fresnel);
        color.a = lerp(color.a, 1.0, fresnel);
        if (LAMPS_ENABLED && globals.lightParams.x > 0.5 && globals.lightParams.w > 0.5)
        {
            // The lamps' shine on the water: each lamp's image in the ripples, a bright broken path leading to it. It is a light's mirror image (a light, so brighter than white
            // where the display has room, as the sun's is); what the layer lets show of what is behind it is not its share, so it is divided by the layer's alpha.
            color.rgb += lampGlint(vertIn.fragWorld, normal, -viewDirection, 0.02, 0.22) * (lightGain(1.0) / max(color.a, 0.25));
        }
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
        float3 reflected = normalize(float3(viewDirection.xy, max(abs(viewDirection.z), 0.02)));
        float3 reflection;
#ifdef RAY_TRACING
        if (globals.rayTracingMore.x > 0.5)
        {
            // Ice is frosted: the ray is turned a little, in a direction that differs from pixel to pixel (a noise that blurs away), instead of the blur's eight taps.
            float turn = 6.2831853 * frac(52.9829189 * frac(dot(vertIn.pos.xy, float2(0.06711056, 0.00583715))));
            float spread = frac(52.9829189 * frac(dot(vertIn.pos.xy + float2(37.0, 11.0), float2(0.06711056, 0.00583715))));
            float3 side = normalize(cross(reflected, float3(0.0, 0.0, 1.0)));
            float3 front = cross(reflected, side);
            float3 frosted = normalize(reflected + (side * cos(turn) + front * sin(turn)) * (0.15 * sqrt(spread)));
            reflection = tracedMirror(vertIn.fragWorld, viewDirection, float3(0.0, 0.0, 1.0), frosted, vertIn.pos.xy);
        }
        else
#endif
        {
            int plane = mirrorPlaneAt(vertIn.fragWorld.z);
            reflection = plane >= 0 ? frostedReflection(vertIn.pos.xy, plane) : skyGradient(reflected);
        }
        color.rgb = lerp(color.rgb, reflection, sheen);
        color.a = lerp(color.a, 1.0, sheen);
        if (LAMPS_ENABLED && globals.lightParams.x > 0.5 && globals.lightParams.w > 0.5)
        {
            // The lamps in the ice: frosted, so a wide soft sheen and not a path.
            color.rgb += lampGlint(vertIn.fragWorld, float3(0.0, 0.0, 1.0), -viewDirection, 0.04, 0.42) * (lightGain(1.0) / max(color.a, 0.25));
        }
    }
    if ((flags & FLAG_MIRROR) != 0u && globals.waterDepth.w > 0.0)
    {
        // White caps: on the crests of the swell over deep water (or water whose depth is not known: the far sea), where the wind blows hard enough to break them, in
        // patches that a noise breaks up.
        float depth = vertIn.fragLight.z;
        float deep = depth <= 0.0 ? 1.0 : smoothstep(2.5, 6.0, depth);
        float windy = saturate((length(globals.cloudLayout.zw) / 30.0 - 0.1) * 1.7);
        float cameraDistance = length(vertIn.fragWorld - globals.cameraPosition.xyz);
        if (deep > 0.0 && windy > 0.0 && cameraDistance < 900.0)
        {
            float time = globals.cloudParams.x;
            float crest;
            float2 crestSlope;
            swellAt(vertIn.fragWorld.xy, time, cameraDistance, crest, crestSlope);
            float2 place = vertIn.fragWorld.xy;
            if (globals.skyParams.w > 0.5)
            {
                place = (floor(place * 4.0) + 0.5) * 0.25;
            }
            float grain = valueNoise(place * 1.9 + float2(time * 0.3, -time * 0.2));
            float cap = smoothstep(lerp(0.95, 0.35, windy), lerp(1.2, 0.6, windy), crest + (grain - 0.5) * 0.9);
            cap *= deep * windy * globals.waterDepth.w * (1.0 - smoothstep(300.0, 900.0, cameraDistance));
            // (the rough patches have most of them; the smooth ones few)
            cap *= lerp(1.0, 0.2 + 1.6 * waterGustHere, waterVariety);
            if (cap > 0.0)
            {
                color.rgb = lerp(color.rgb, float3(0.94, 0.97, 1.0) * lightFlat, cap * 0.85);
                color.a = lerp(color.a, 1.0, cap * 0.9);
            }
        }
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
    color.rgb = capHighlights(color.rgb);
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
