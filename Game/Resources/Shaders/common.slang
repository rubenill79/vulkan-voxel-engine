// Declarations shared by the game's shaders: the vertex layout, the per-frame uniforms and the model transform.
// Each shader #includes this file and still compiles to a SPIR-V module of its own.

// The mesh vertex inputs. The locations must match Vertex and InstanceData in the C++ code.
struct VSInput
{
    // Vertex binding 0: the mesh's vertices, 16 bytes each.
    // xyz: the position in the mesh's own units (the draw's model matrix turns it into blocks); w: the texture
    // coordinates, two 7-bit numbers in eighths of a tile, u in the low bits.
    [[vk::location(0)]] int4 inPosition;
    // rgb: the color, stored as its square root; a: the layer of the material's texture array, out of 255.
    [[vk::location(1)]] float4 inColorLayer;
    // Surface normal (xyz) and ambient occlusion (w, 1 = fully lit). A zero normal means "unlit".
    [[vk::location(4)]] float4 inLighting;
    // Vertex binding 1, advancing once per draw: the columns of the draw's model matrix.
    [[vk::location(5)]] float4 inModelColumn0;
    [[vk::location(6)]] float4 inModelColumn1;
    [[vk::location(7)]] float4 inModelColumn2;
    [[vk::location(8)]] float4 inModelColumn3;
};

// Set 0: per-frame globals, shared by every draw in the frame. Matches GlobalUniforms in Renderer.cpp.
struct GlobalUniforms
{
    float4x4 view;
    float4x4 proj;
    float4 sunDirection;  // xyz: unit vector from the scene toward the sun
    float4 sunColor;      // rgb: linear color with the intensity multiplied in
    float4 ambientColor;  // rgb
    float4x4 sunViewProj; // world space to the shadow map's clip space
    // x: how far to push a surface along its normal before the shadow lookup (world units)
    // y: the size of a shadow map texel in texture coordinates
    // z: depth bias, in the shadow map's 0..1 depth units
    // w: 1 if the sun casts shadows
    float4 shadowParams;
    float4 cameraPosition; // xyz: where the camera is
    float4 skyColor;       // rgb: the color of the sky overhead
    // xy: the point distances are measured from, z: where the fade starts, w: where it is complete
    float4 fogParams;
    // x: time in seconds (it also moves the water and the stars), y: coverage (0..1), z: 1 for blocky clouds,
    // w: opacity (0 = no clouds)
    float4 cloudParams;
    // x: height of the lowest layer, y: distance between layers, zw: the wind, in blocks per second
    float4 cloudLayout;
    // x: size of the biggest cloud shapes, yz: the distances from the camera where clouds fade out, w: how much
    // of the sun's light a solid cloud blocks (0 = the clouds cast no shadows)
    float4 cloudMore;
    // The camera's axes in the world, scaled so that the ray through the point (x, y) of the picture, with x and y from
    // -1 to 1, is forward + right * x + up * y.
    float4 cameraRight;
    float4 cameraUp;
    float4 cameraForward;
    // rgb: the color of the sky at the horizon, a: how strongly the sky glows at sunrise and sunset
    float4 skyHorizon;
    float4 moonDirection;  // xyz: unit vector from the scene toward the moon
    // x: the sun's angular radius, y: the moon's (radians), z: how many stars there are (0..1), w: 1 if the sun, the
    // moon and the stars are square
    float4 skyParams;
    // x: how much sky shows in water seen from above (0..1), y: how much it ripples (0..1), z: 1 if water mirrors the sky,
    // w: 1 while a reflection is drawn, whose sky has no sun and moon (the water adds them: see skyBodiesOver())
    float4 waterParams;
    float4 moonColor;      // rgb: the color of the moon
    // x: how thick a blocky cloud is, y: how much its columns vary in height (0..0.9)
    float4 cloudShape;
    // xyz: the heights of the water surfaces that have a reflection of the terrain this frame
    float4 mirrorHeights;
    // x: how many of them there are (0 while a reflection is drawn), yz: one over the size of the picture, in pixels, w: how
    // much the ripples move a reflection, in fractions of the picture
    float4 mirrorParams;
    // x: 1 while a reflection is drawn, y: the height it is cut off at: nothing below it is drawn
    float4 mirrorClip;
    // x: 1 if there is haze, y: how thick it is at height 0 (one over the visibility, in blocks), z: one over how high it reaches, w: how
    // much mist lies low over the land at sunrise and sunset (0..1)
    float4 airParams;
    // x: how bright the shafts of light are (0: the sun's light in the air is worked out without shadows), y: how many steps along a
    // ray they take, z: how far along the rays of the sky, in blocks
    float4 shaftParams;
    // xy: the point the chunks dissolve into the far terrain around, z: where the dissolving starts, w: where the chunks are gone
    float4 fadeParams;
    // x: how many samples a pixel has (a dissolving chunk covers that many levels of them)
    float4 fadeMore;
    // The weather (see the fronts below). x: how much it is set by hand (0..1), y: the wetness set by hand, z: how much of what falls is
    // snow when it is set by hand (negative: as the climate says), w: the height it falls from (the bottom of the clouds)
    float4 weatherParams;
    // xy: where the fronts' pattern is (added to the position times WEATHER_FRONT_FREQUENCY), z: what is added to their wetness, w: 1 if
    // there are fronts (else the clouds are as set and nothing falls)
    float4 weatherFront;
    // xy: the corner of the climate map, z: the size of its cells, in blocks, w: how much snow has settled on the ground (0..1)
    float4 weatherGrid;
    // xy: where the camera looks, z and w: how much rain and snow there is, compared with the usual (0..2)
    float4 weatherView;
    // xy: the middle of the area the weather is set by hand in, z: out to where it is all there, w: where it ends
    float4 weatherHand;
    // x: how wet the ground is (0..1), y: how hard it rains where the camera looks (0..1)
    float4 weatherSurface;
    // x: 1 if the world's surfaces are lit as materials (see Renderer::setTerrainPbr())
    float4 materialParams;
    // x: how much the depth of the water shows in it (0..1; 0: as it was), y: how much light the ripples focus on the floor (0..1), z: how much foam lies on the shores (0..1), w: how much the sea swells (0..1)
    float4 waterDepth;
    // x: how much the water varies from place to place (0..1; 0: the same everywhere)
    float4 waterMore;
    // x: how much the plants sway in the wind (0..1; 0: rigid, as they were)
    float4 plantParams;
    // The tiles (layers of the world's texture) of foliage that sways, a bit for each: bit (tile & 31) of word (tile >> 5)
    uint4 swayTiles;
    // x: 1 if the sun's shadows are traced with rays (and the shadow map is not drawn), y: the tangent of the half angle the sun's disc spans (how soft the edge of a
    // shadow is), z: how many rays a pixel at the edge of a shadow takes at most, w: how far a ray from a surface to the sun goes, in blocks
    float4 rayTracingParams;
    // x: 1 if reflections are traced, y: how far a reflection ray goes, in blocks (what it does not hit is the sky), zw: not used
    float4 rayTracingMore;
    // x: how many lamps shine (at most MAX_POINT_LIGHTS), y: how many of them (the nearest) cast shadows found with rays, z: the strength of the lamps' glow (glow.slang),
    // w: 1 if water and ice show the lamps' shine (lampGlint())
    float4 lightParams;
    // What the display can show (see lightGain() and softClip()). x: how much brighter than white the things that are lights are drawn: 1 on an SDR display, in the HDR mode what the monitor has
    // room for above paper white (as far as the player's "Highlights" asks); y: where a highlight brighter than the picture holds is brought to (1 on SDR, in the HDR mode a little over twice the room
    // above white; with the player's Highlights at 0 it is white, as on SDR), z: where that bringing down starts (0.85 on SDR; 1 in the HDR mode, which leaves what is under white as it
    // is), w: 1 in the HDR mode
    float4 displayParams;
    // The smoke, steam and sparks of the machines (particles.slang). x: how many emitters there are (at most 64), y: how many of the particles are drawn (0..1), zw: not used
    float4 particleParams;
    // The emitters, the nearest first, four float4 each: xyz where and w the size (0: the kind's); x when it began, y when it ended, z the rate (0: the kind's), w how strong;
    // x the kind, y its seed, z the scale; and x when its run before that began, y when it ended
    float4 particleEmitters[256];
    // The lamps, the nearest first: xyz where each is and w how far it reaches (nothing farther is lit by it), and the color of its light with its brightness
    float4 lightPositions[32];
    float4 lightColors[32];
    // The climate map, WEATHER_GRID by WEATHER_GRID cells (x fastest), each for the middle of its cell: x how wet a front has to be for
    // rain there, y how much of what falls is snow, z the height of the ground
    float4 weatherClimate[256];
};
[[vk::binding(0, 0)]] ConstantBuffer<GlobalUniforms> globals;

// Set 0 binding 1: the sun's shadow map, compared against.
[[vk::binding(1, 0)]] Sampler2DShadow shadowMap;

// Set 0 binding 5: the sky's colors in every direction, baked once a frame by skymap.slang into a cube map whose levels are the sky blurred for rougher and
// rougher surfaces (see skyEnvironment()); binding 8: how much light the sky gives a surface that faces each direction, for the ambient light (see skyAmbient()).
[[vk::binding(5, 0)]] SamplerCube skyCube;
[[vk::binding(8, 0)]] SamplerCube skyIrradiance;

#ifdef RAY_TRACING
// Set 0 binding 6: what rays are traced against (see RayTracing in the C++ code): a copy of the shadow-casting meshes and models in range, as they are placed in the
// world. Binding 7: for each instance (its InstanceID()) where the vertices and indices of the mesh it is a copy of are, which a shader reads the triangle a ray hit
// through.
[[vk::binding(6, 0)]] RaytracingAccelerationStructure sceneTlas;

struct RtInstance
{
    uint64_t vertices; // the address of the mesh's first vertex, and of its first index
    uint64_t indices;
    uint kind;         // 1: the pool's 16-byte vertices, 2: a model's (eight floats each: position, normal, texture coordinates)
    float tintR;       // a model's average color
    float tintG;
    float tintB;
};
[[vk::binding(7, 0)]] StructuredBuffer<RtInstance> rtInstances;

// Whether anything is in the way along a ray: one query that ends at the first hit it finds (every triangle counts: nothing in the structure is see-through).
bool rayBlocked(float3 origin, float3 direction, float reach)
{
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = reach;
    // (Only what casts shadows: instance mask bit 1. The faces that reflections look at are in the structure too, under bit 2.)
    query.TraceRayInline(sceneTlas, RAY_FLAG_NONE, 0x01, ray);
    query.Proceed();
    return query.CommittedStatus() != COMMITTED_NOTHING;
}

// How much of the sun reaches a surface point, from 0 (in shadow) to 1, found with rays toward the sun instead of the shadow map: exact wherever the structure reaches,
// and soft where the sun's disc is only partly hidden (the edge of a shadow is as wide as the occluder is far away, times the disc's size). `normal` is the surface's: the
// ray starts a little out of it, which keeps the surface from shadowing itself. How many rays it takes is set by rayTracingParams.z:
//   1: one ray to a place of the disc that is different in each pixel (the soft edge is a dither of lit and shadowed pixels: nearly as cheap as a hard shadow);
//   2: two, from opposite sides of the disc (three grades of light across the edge);
//   3 or more: a ray from the middle and two to opposite sides settle the pixels that are all lit or all shadowed (nearly all of them), and only a pixel at an edge takes the
//      rest, spread over the disc (the best looking, and the dearest: the pixels at an edge make the whole group of pixels they are shaded with wait for them).
// The places on the disc are turned a different way in each pixel (interleaved gradient noise), so that what is left of the steps is noise and not bands.
// Far from the camera the edge is under a pixel wide and takes one ray.
float tracedSunVisibility(float3 position, float3 normal, float2 pixel)
{
    float3 toSun = globals.sunDirection.xyz;
    float3 origin = position + normal * (0.02 + 1.0e-6 * length(position));
    float reach = globals.rayTracingParams.w;
    float soft = globals.rayTracingParams.y;
    int rays = int(globals.rayTracingParams.z + 0.5);
    if (soft <= 0.0)
    {
        return rayBlocked(origin, toSun, reach) ? 0.0 : 1.0;
    }
    if (distance(position, globals.cameraPosition.xyz) > 160.0)
    {
        rays = 1;
    }
    float3 up = abs(toSun.z) < 0.95 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 side = normalize(cross(up, toSun));
    float3 front = cross(toSun, side);
    float turn = frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    float spread = frac(52.9829189 * frac(dot(pixel + float2(37.0, 11.0), float2(0.06711056, 0.00583715))));
    float angle = 6.2831853 * turn;
    if (rays <= 2)
    {
        float radius = sqrt(spread) * soft;
        float3 offset = (side * cos(angle) + front * sin(angle)) * radius;
        float sum = rayBlocked(origin, normalize(toSun + offset), reach) ? 0.0 : 1.0;
        if (rays == 1)
        {
            return sum;
        }
        float3 opposite = (side * cos(angle) + front * sin(angle)) * (sqrt(frac(spread + 0.5)) * soft);
        sum += rayBlocked(origin, normalize(toSun - opposite), reach) ? 0.0 : 1.0;
        return 0.5 * sum;
    }
    float lit = rayBlocked(origin, toSun, reach) ? 0.0 : 1.0;
    float3 edge = (side * cos(angle) + front * sin(angle)) * soft;
    float a = rayBlocked(origin, normalize(toSun + edge), reach) ? 0.0 : 1.0;
    float b = rayBlocked(origin, normalize(toSun - edge), reach) ? 0.0 : 1.0;
    if (a == lit && b == lit)
    {
        return lit;
    }
    float sum = lit + a + b;
    for (int i = 3; i < rays; ++i)
    {
        float radius = sqrt((float(i) + 0.5) / float(rays));
        float around = angle + float(i) * 2.39996323;
        float3 offset = (side * cos(around) + front * sin(around)) * (radius * soft);
        sum += rayBlocked(origin, normalize(toSun + offset), reach) ? 0.0 : 1.0;
    }
    return sum / float(rays);
}
#endif

// model * (position, 1), written out column by column so it doesn't depend on matrix layout rules.
float4 modelToWorld(float3 position, float4 column0, float4 column1, float4 column2, float4 column3)
{
    return column0 * position.x + column1 * position.y + column2 * position.z + column3;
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

// ---- The clouds. Their pattern is worked out here, because two shaders need exactly the same one: cloud.slang draws
// them, and scene.slang darkens the ground under them (the shadows). ----

static const int CLOUD_SHEETS = 3;
static const float CLOUD_CELL = 28.0; // how big a square is, in blocky clouds

// The pattern of blocky clouds is worked out once a frame for the squares around the camera and kept in a picture
// (cloudmap.slang bakes it, one channel per sheet), because every pixel of a cloud, every pixel of the ground that the
// clouds shade and every pixel of water that mirrors them would otherwise work the same noise out again. The picture holds
// this many squares across, and wraps: the square with the whole-number position (x, y) is at the texel (x, y) modulo this.
// It must match CloudMap.cpp.
static const int CLOUD_MAP_SIZE = 512;
// How far from the camera over the ground the picture is known to be right (a little less than half of it), in blocks.
static const float CLOUD_MAP_REACH = (CLOUD_MAP_SIZE / 2 - 4) * CLOUD_CELL;

// A random number from 0 to 1 for each whole-number position.
float hash21(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

// Smooth noise: the four random numbers around a point, blended.
float valueNoise(float2 p)
{
    float2 cell = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(cell);
    float b = hash21(cell + float2(1.0, 0.0));
    float c = hash21(cell + float2(0.0, 1.0));
    float d = hash21(cell + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// ---- The weather fronts. The game works out the same (WeatherController.cpp): keep them alike. ----

static const float WEATHER_FRONT_FREQUENCY = 1.0 / 1000.0;
static const int WEATHER_GRID = 16;
static const float WEATHER_HAND_THRESHOLD = 0.65;

// The climate at a place, blended from the four cells of the climate map around it (the map's edge carries on beyond it).
float4 weatherClimateAt(float2 worldXY)
{
    float2 g = clamp((worldXY - globals.weatherGrid.xy) / globals.weatherGrid.z - 0.5, 0.0, float(WEATHER_GRID - 1) - 0.001);
    int2 i = int2(floor(g));
    float2 f = g - float2(i);
    int base = i.y * WEATHER_GRID + i.x;
    float4 bottom = lerp(globals.weatherClimate[base], globals.weatherClimate[base + 1], f.x);
    float4 top = lerp(globals.weatherClimate[base + WEATHER_GRID], globals.weatherClimate[base + WEATHER_GRID + 1], f.x);
    return lerp(bottom, top, f.y);
}

// How much the weather is set by hand at a place: all of it in the area it is set in, and none far from there.
float weatherByHand(float2 worldXY)
{
    return globals.weatherParams.x * (1.0 - smoothstep(globals.weatherHand.z, globals.weatherHand.w, distance(worldXY, globals.weatherHand.xy)));
}

// How much snow lies on the ground at a place, from 0 to 1: how much has settled (it grows while it snows where the camera looks, and melts
// when it stops) where the climate is one of snow.
float weatherSnowCover(float2 worldXY)
{
    float cover = globals.weatherGrid.w;
    if (cover <= 0.001)
    {
        return 0.0;
    }
    float4 climate = weatherClimateAt(worldXY);
    float hand = globals.weatherParams.x * (1.0 - smoothstep(globals.weatherHand.z, globals.weatherHand.w, distance(worldXY, globals.weatherHand.xy)));
    float share = globals.weatherParams.z < 0.0 ? climate.y : lerp(climate.y, globals.weatherParams.z, hand);
    return cover * smoothstep(0.3, 0.7, share);
}

// How wet the ground is at a place, from 0 to 1: how wet it has got (it grows while it rains where the camera looks, and dries when it
// stops) where the climate is not one of snow.
float weatherWetCover(float2 worldXY)
{
    float wet = globals.weatherSurface.x;
    if (wet <= 0.001)
    {
        return 0.0;
    }
    float4 climate = weatherClimateAt(worldXY);
    float hand = globals.weatherParams.x * (1.0 - smoothstep(globals.weatherHand.z, globals.weatherHand.w, distance(worldXY, globals.weatherHand.xy)));
    float share = globals.weatherParams.z < 0.0 ? climate.y : lerp(climate.y, globals.weatherParams.z, hand);
    return wet * (1.0 - smoothstep(0.3, 0.7, share));
}

// How wet a front has to be for rain at a place with this climate (`hand`: how much the weather is set by hand there).
float weatherThreshold(float4 climate, float hand)
{
    return lerp(climate.x, WEATHER_HAND_THRESHOLD, hand);
}

// How much of what falls at a place with this climate is snow.
float weatherSnow(float4 climate, float hand)
{
    return globals.weatherParams.z < 0.0 ? climate.y : lerp(climate.y, globals.weatherParams.z, hand);
}

// The fronts' noise, from 0 to 1 (mostly between 0.3 and 0.7): three layers of smooth noise.
float frontNoise(float2 p)
{
    float sum = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 3; ++i)
    {
        sum += amplitude * valueNoise(p);
        p = p * 2.03 + float2(17.1, 9.2);
        amplitude *= 0.5;
    }
    return sum / 0.875;
}

// How wet the weather is at a place: the fronts', or the one set by hand.
float frontWetness(float2 worldXY)
{
    float fronts = frontNoise(worldXY * WEATHER_FRONT_FREQUENCY + globals.weatherFront.xy) + globals.weatherFront.z;
    return lerp(fronts, globals.weatherParams.y, weatherByHand(worldXY));
}

// How overcast it is at a place, from 0 to 1: the clouds thicken as a front gets near the wetness of rain.
float weatherOvercast(float2 worldXY)
{
    if (globals.weatherFront.w < 0.5)
    {
        return 0.0;
    }
    float threshold = weatherThreshold(weatherClimateAt(worldXY), weatherByHand(worldXY));
    return smoothstep(threshold - 0.12, threshold, frontWetness(worldXY));
}

// How hard it rains or snows at a place, from 0 to 1.
float weatherPrecipitation(float2 worldXY)
{
    if (globals.weatherFront.w < 0.5)
    {
        return 0.0;
    }
    float threshold = weatherThreshold(weatherClimateAt(worldXY), weatherByHand(worldXY));
    return smoothstep(threshold, threshold + 0.08, frontWetness(worldXY));
}

// Four layers of noise, each twice as fine and half as strong as the one before, from 0 to 1.
float cloudNoise(float2 p)
{
    float sum = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 4; ++i)
    {
        sum += amplitude * valueNoise(p);
        p = p * 2.03 + float2(17.1, 9.2);
        amplitude *= 0.5;
    }
    return sum / 0.9375;
}

// How far a sheet's pattern has drifted with the wind, in blocks: the pattern at a place is what was at that place
// minus this. Each sheet drifts a little differently from the others, which gives depth as the camera moves.
float2 cloudDrift(float sheet)
{
    return globals.cloudLayout.zw * (1.0 + 0.3 * sheet) * globals.cloudParams.x;
}

// How dense a blocky sheet is in the square with this whole-number position in its pattern (which drifts with the wind),
// before it is cut off at the coverage. This is the noise itself, which is what the picture is baked from.
float cloudCellNoise(float2 cell, float sheet)
{
    float2 center = (cell + 0.5) * CLOUD_CELL;
    // (Under a front the clouds are thick; the square's place in the world is its place in the pattern, which drifts, plus the drift.)
    return saturate(cloudNoise(center / globals.cloudMore.x + float2(37.2, 11.7) * sheet) + 0.65 * weatherOvercast(center + cloudDrift(sheet)));
}

// Where the picture starts: the first square it holds along each axis, for a sheet. It is centered on the camera (in the
// pattern's own place, which drifts with the wind), so it is different every frame.
int2 cloudMapOrigin(float sheet)
{
    return int2(floor((globals.cameraPosition.xy - cloudDrift(sheet)) / CLOUD_CELL)) - CLOUD_MAP_SIZE / 2;
}

#ifdef CLOUD_MAP_BAKE
// The baking shader is the one that fills the picture, so it can't read it.
float cloudCellDensity(float2 cell, float sheet)
{
    return cloudCellNoise(cell, sheet);
}
#else
[[vk::binding(2, 0)]] Texture2D<float4> cloudMap;

// The same, read from the picture: only for the squares within CLOUD_MAP_REACH of the camera.
float cloudCellDensity(float2 cell, float sheet)
{
    return cloudMap.Load(int3(int2(cell) & (CLOUD_MAP_SIZE - 1), 0))[int(sheet + 0.5)];
}
#endif

// How dense a sheet of cloud is above a place on the ground, before it is cut off at the coverage. In blocky clouds it is
// the same all over a square (and nothing beyond where the picture reaches: that is far past where clouds fade out).
float cloudDensityAt(float2 worldXY, float sheet)
{
    float2 position = worldXY - cloudDrift(sheet);
    if (globals.cloudParams.z > 0.5)
    {
        float2 fromCamera = abs(worldXY - globals.cameraPosition.xy);
        if (max(fromCamera.x, fromCamera.y) > CLOUD_MAP_REACH)
        {
            return 0.0;
        }
        return cloudCellDensity(floor(position / CLOUD_CELL), sheet);
    }
    return saturate(cloudNoise(position / globals.cloudMore.x + float2(37.2, 11.7) * sheet) + 0.65 * weatherOvercast(worldXY));
}

// The height a sheet is taken to be at when a line crosses it (to the sun, or a mirrored ray): its height, or in blocky
// clouds, which are slabs, the middle of it.
float cloudSheetHeight(float sheet)
{
    float bottom = globals.cloudLayout.x + sheet * globals.cloudLayout.y;
    return globals.cloudParams.z > 0.5 ? bottom + 0.5 * globals.cloudShape.x : bottom;
}

// Where the density turns into cloud: more coverage lowers it.
float cloudThreshold()
{
    return lerp(0.70, 0.34, globals.cloudParams.y);
}

// How much cloud there is where the density is this: soft edges, or hard ones in blocky clouds.
float cloudAlphaFromDensity(float density)
{
    float threshold = cloudThreshold();
    if (globals.cloudParams.z > 0.5)
    {
        return density > threshold ? 1.0 : 0.0;
    }
    return smoothstep(threshold, threshold + 0.16, density);
}

// How solid a sheet is (the higher sheets are a little thinner).
float cloudSheetOpacity(float sheet)
{
    return globals.cloudParams.w * (1.0 - 0.2 * sheet);
}

// How much of the sun's light reaches a point through the clouds, from 0 to 1 (1 with no cloud in the way): the
// light comes along a line to the sun, and each sheet above the point takes its share where the line crosses it.
float cloudSunTransmittance(float3 world, float3 towardSun)
{
    float strength = globals.cloudMore.w;
    if (strength <= 0.0 || globals.cloudParams.w <= 0.0 || towardSun.z <= 0.02)
    {
        return 1.0;
    }
    float transmittance = 1.0;
    for (int sheet = 0; sheet < CLOUD_SHEETS; ++sheet)
    {
        float altitude = cloudSheetHeight(float(sheet));
        if (altitude <= world.z)
        {
            continue; // the sheet is not above the point
        }
        float2 crossing = world.xy + towardSun.xy * ((altitude - world.z) / towardSun.z);
        float cloud = cloudAlphaFromDensity(cloudDensityAt(crossing, float(sheet))) * cloudSheetOpacity(float(sheet));
        transmittance *= 1.0 - cloud * strength;
    }
    return transmittance;
}

// ---- The sky. What is in it is worked out here, because the sky itself (sky.slang), the far terrain that fades into it
// and the water that mirrors it (scene.slang) all have to agree on it. ----

static const float MOON_CELLS = 8.0; // how many squares across the moon is, in blocky style

// The unit vector along a flat direction; a zero one stays zero instead of turning into NaN.
float2 flatDirection(float2 v)
{
    return v * rsqrt(max(dot(v, v), 1e-8));
}

// How much brighter than white a light is drawn (the sun's disc, a lamp's bulb and halo): nothing on an SDR display, where the picture holds no more than 1 and a light is
// white; in the HDR mode up to what the monitor has room for above paper white. `share` is how much of that a thing takes: the sun all of it, the moon and the stars part.
float lightGain(float share)
{
    return 1.0 + (globals.displayParams.x - 1.0) * share;
}

// The sun's color without its brightness (which is zero at night): what its disc and its glow are tinted with.
float3 sunHue()
{
    float3 color = globals.sunColor.rgb;
    return color / max(max(color.r, max(color.g, color.b)), 0.001);
}

// How much of the sun there is to see as it sets: 1 while it is up, 0 once it is down.
float sunShows()
{
    return smoothstep(-0.12, 0.05, globals.sunDirection.z);
}

// The color of the sky's glow at sunrise and sunset, by how high the sun is (its height, the sine of its elevation): purple
// once the sun is well below the horizon, then pink, red where it touches the horizon, orange as it climbs, and gold.
float3 twilightColor(float sunHeight)
{
    float3 color = lerp(float3(0.30, 0.12, 0.45), float3(0.95, 0.30, 0.38), smoothstep(-0.20, -0.06, sunHeight));
    color = lerp(color, float3(1.0, 0.36, 0.10), smoothstep(-0.06, 0.02, sunHeight));
    color = lerp(color, float3(1.0, 0.62, 0.25), smoothstep(0.02, 0.12, sunHeight));
    return lerp(color, float3(1.0, 0.82, 0.55), smoothstep(0.12, 0.30, sunHeight));
}

// How strong that glow is: none in the night, growing as the sun sets, most around the horizon, and gone once the sun is
// well up.
float twilightStrength(float sunHeight)
{
    return smoothstep(-0.32, -0.04, sunHeight) * (1.0 - smoothstep(0.02, 0.36, sunHeight)) * globals.skyHorizon.w;
}

// The color clouds are lit to: white in daylight and dark at night, like the surfaces they hang over; at sunrise and
// sunset they catch the glow of the sky, which makes them pink and orange.
float3 cloudLightColor()
{
    float sunHeight = globals.sunDirection.z;
    float3 sunLight = globals.sunColor.rgb * saturate(sunHeight + 0.1);
    float3 glow = twilightColor(sunHeight) * (twilightStrength(sunHeight) * 0.45);
    return saturate(globals.ambientColor.rgb * 1.5 + sunLight + glow);
}

// The sky's color in a direction, without the sun, the moon, the stars and the glow around the sun: a gradient from the horizon up
// to the color overhead, with the glow of sunrise and sunset (around the sun, and a fainter one opposite it). It is also the
// color of the air.
float3 skyBase(float3 dir)
{
    float3 sun = globals.sunDirection.xyz;
    float height = max(dir.z, 0.0);
    float3 color = lerp(globals.skyHorizon.rgb, globals.skyColor.rgb, sqrt(height));

    // The glow of the sky when the sun is at the horizon: bright toward the sun, and low down. Opposite the sun there is a
    // fainter, pinker band of it (the shadow of the Earth on the air, with the light it lets through above).
    float glowStrength = twilightStrength(sun.z);
    if (glowStrength > 0.0)
    {
        float3 glow = twilightColor(sun.z);
        float sameSide = saturate(dot(flatDirection(sun.xy), flatDirection(dir.xy)) * 0.5 + 0.5);
        color += glow * (glowStrength * exp(-height * 4.0) * (0.12 + 0.88 * pow(sameSide, 3.0)) * 0.8);
        color += lerp(glow, float3(0.85, 0.45, 0.60), 0.5) *
                 (glowStrength * exp(-height * 9.0) * pow(1.0 - sameSide, 3.0) * 0.3);
    }

    return color;
}

// The glow of the air around the sun: a wide soft one, and a tight bright one (tinted by the sun's color).
float sunGlowShape(float3 dir)
{
    float towardSun = saturate(dot(dir, globals.sunDirection.xyz));
    return (0.22 * pow(towardSun, 6.0) + 0.5 * pow(towardSun, 60.0)) * sunShows();
}

// The sky's color in a direction with its glow around the sun, which `glowScale` can dim (see airSunShare()).
float3 skyGradientScaled(float3 dir, float glowScale)
{
    return skyBase(dir) + sunHue() * (sunGlowShape(dir) * glowScale);
}

float3 skyGradient(float3 dir)
{
    return skyGradientScaled(dir, 1.0);
}

// The baked sky (see skymap.slang): a cube map of what a surface mirrors, in the world's axes. Its first level is the sky as it is, the ones after it are the same
// sky as a rougher and rougher surface mirrors it (blurred by the lobe of the GGX shine), the last being all of it together. SKY_CUBE_SIZE is the first level's
// size, SKY_CUBE_LEVELS how many there are, and SKY_IRRADIANCE_SIZE the size of the irradiance map; they must match SkyMap.hpp.
static const int SKY_CUBE_SIZE = 32;
static const int SKY_CUBE_LEVELS = 5;
static const int SKY_IRRADIANCE_SIZE = 8;
// A direction at or below the horizon is looked up as if it were this far above it, for the sky itself (the ground is blended in below).
static const float SKY_FLOOR = 0.03;

// The sky as the sky and the ground together look from the camera in a direction (a unit vector): the gradient and the glows above the horizon, the dull ground
// below it. Neither has the sun's disc, the moon, the stars or the clouds, which are drawn where they are seen (what is mirrored of the sun is its own GGX shine).
float3 skyRadianceWith(float3 dir, bool glow)
{
    float3 above = dir.z >= SKY_FLOOR ? dir : normalize(float3(flatDirection(dir.xy), SKY_FLOOR));
    float3 sky = glow ? skyGradient(above) : skyBase(above);
    float3 ground = globals.ambientColor.rgb * 0.7;
    return lerp(ground, sky, smoothstep(-0.2, 0.05, dir.z));
}

// What a surface mirrors of the sky in a direction (a unit vector) when its roughness is `roughness` (0 to 1), from the cube map.
float3 skyEnvironment(float3 dir, float roughness)
{
    return skyCube.SampleLevel(dir, roughness * float(SKY_CUBE_LEVELS - 1)).rgb;
}

// The ambient light that reaches a surface which faces `normal` (a unit vector): the color of the light the world has (globals.ambientColor, which sets its
// brightness) in the proportions of the sky and the ground that the surface faces, so that a top is lit by the sky, a side by the horizon, and a bottom by the ground;
// at the average of all the directions it is exactly the ambient color.
float3 skyAmbient(float3 normal)
{
    return globals.ambientColor.rgb * skyIrradiance.SampleLevel(normal, 0.0).rgb;
}

// The stars: a point in some of the cells of a grid laid over the sky (rows of elevation, each cut into as many cells
// around as fit at that height, so that they are all about the same size), each star a little different, and twinkling.
// `pixel` is how many radians a pixel covers: a star is never thinner than that.
float3 stars(float3 dir, float pixel)
{
    const float CELL = 0.0087; // radians: half a degree
    const float TURN = 6.2831853;
    float elevation = asin(clamp(dir.z, -1.0, 1.0));
    float row = floor(elevation / CELL);
    float cellsAround = max(1.0, floor(TURN * cos((row + 0.5) * CELL) / CELL));
    float azimuth = atan2(dir.y, dir.x) + 0.5 * TURN;
    float2 cell = float2(row, floor(azimuth / TURN * cellsAround));
    if (hash21(cell) < 0.965)
    {
        return float3(0.0, 0.0, 0.0);
    }
    // Where in the cell the star is: kept off the edges, so that they don't cut it off.
    float2 inside = float2(hash21(cell + 17.1), hash21(cell + 41.7)) * 0.6 + 0.2;
    float2 offset = float2((azimuth - (cell.y + inside.x) / cellsAround * TURN) * cos(elevation),
                           elevation - (row + inside.y) * CELL);
    float gap = globals.skyParams.w > 0.5 ? max(abs(offset.x), abs(offset.y)) : length(offset);
    float radius = max(0.0009, pixel);
    float shine = saturate(1.0 - gap / radius) * saturate(0.0009 / radius);
    float twinkle = 0.75 + 0.25 * sin(globals.cloudParams.x * (1.5 + 3.0 * hash21(cell + 5.7)) + 40.0 * hash21(cell + 9.3));
    float3 tint = lerp(float3(0.75, 0.85, 1.0), float3(1.0, 0.9, 0.72), hash21(cell + 3.9));
    return tint * (shine * twinkle * (0.35 + 0.65 * hash21(cell + 21.5)));
}

// The unit vector that points to the right of a body in the sky (the sun or the moon) as it is seen; up is
// cross(right, toBody). `toBody` is the unit vector to its middle.
float3 bodyRight(float3 toBody)
{
    float3 axis = abs(toBody.z) < 0.99 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    return normalize(cross(toBody, axis));
}

// Where a direction is on a body in the sky: its offset from the body's middle to its right and up, in radii (so that its
// edge is at 1).
float2 bodyOffset(float3 dir, float3 toBody, float3 right, float radius)
{
    float3 up = cross(right, toBody);
    return float2(dot(dir, right), dot(dir, up)) / radius;
}

// How much of a pixel a body covers: 1 inside its edge, 0 outside, blended over one pixel (`pixel` is how many radii that
// is). The body is a disc, or in blocky style a square.
float bodyCoverage(float2 offset, float pixel)
{
    float edgeDistance = globals.skyParams.w > 0.5 ? max(abs(offset.x), abs(offset.y)) : length(offset);
    return saturate((1.0 - edgeDistance) / max(pixel, 1e-5) + 0.5);
}

// The moon at a place on its disc. Its lit part faces the sun, wherever the sun is compared with it (so the phase is the
// sun's and the moon's places in the sky, not a setting); it has dark patches, and in blocky style it is a few coarse squares.
float3 moonSurface(float2 offset, float3 right)
{
    float3 toMoon = globals.moonDirection.xyz;
    float3 up = cross(right, toMoon);
    float2 spot = offset;
    if (globals.skyParams.w > 0.5)
    {
        spot = (floor((offset * 0.5 + 0.5) * MOON_CELLS) + 0.5) / MOON_CELLS * 2.0 - 1.0;
    }
    // The surface faces the viewer, so its normal is (spot, out of the disc), and the sun's direction is given in the same
    // axes (right, up, and toward the viewer, which is away from the moon).
    float3 normal = normalize(float3(spot, sqrt(max(1.0 - dot(spot, spot), 0.0))));
    float3 sun = globals.sunDirection.xyz;
    float3 lightDirection = float3(dot(sun, right), dot(sun, up), dot(sun, -toMoon));
    float lit = smoothstep(-0.05, 0.2, dot(normal, lightDirection));
    float maria = smoothstep(0.45, 0.6, valueNoise(spot * 2.4 + 7.3));
    float3 albedo = globals.moonColor.rgb * (1.0 - 0.38 * maria);
    return albedo * (0.06 + lit); // the part in the dark is a little lit by the Earth
}

// The moon and the sun over a color (the sky without them): their discs, and the moon's phase and the reddening of both. `visibility`
// says how much of them shows, 1 where nothing is in front of them. See skyColorAt() for `pixel` and `gain`.
float3 skyBodiesOver(float3 color, float3 dir, float pixel, float gain, float visibility)
{
    float3 sun = globals.sunDirection.xyz;
    float3 toMoon = globals.moonDirection.xyz;
    float aboveHorizon = smoothstep(-0.02, 0.04, dir.z);

    // The moon's disc, over the stars.
    float moonRadius = globals.skyParams.y;
    float3 moonRight = bodyRight(toMoon);
    float2 moonOffset = bodyOffset(dir, toMoon, moonRight, moonRadius);
    float moonCover = bodyCoverage(moonOffset, pixel / moonRadius) * step(0.0, dot(dir, toMoon)) * aboveHorizon * visibility;
    if (moonCover > 0.0)
    {
        color = lerp(color, moonSurface(moonOffset, moonRight) * (gain * lightGain(0.6)), moonCover);
    }

    // The sun's disc, over everything.
    float sunRadius = globals.skyParams.x;
    float2 sunOffset = bodyOffset(dir, sun, bodyRight(sun), sunRadius);
    float sunCover = bodyCoverage(sunOffset, pixel / sunRadius) * step(0.0, dot(dir, sun)) * aboveHorizon * sunShows() * visibility;
    return lerp(color, sunHue() * (1.35 * gain * lightGain(1.0)), sunCover);
}

// Everything in the sky in a direction: the gradient, the stars, the moon and the sun with their glow. `pixel` is how many
// radians a pixel covers there (it keeps the stars and the edges of the discs from being thinner than one), and `gain` how much
// brighter than the sky the sun and the moon are drawn: a picture can't hold much more than 1, but when the water mirrors them
// only part of them is seen, and they need to start out brighter to still show. In a reflection of the terrain (waterParams.w)
// the discs are left out, to be added by the water.
float3 skyColorAt(float3 dir, float pixel, float gain, float glowScale)
{
    float3 sun = globals.sunDirection.xyz;
    float3 toMoon = globals.moonDirection.xyz;
    float3 color = skyGradientScaled(dir, glowScale);
    float aboveHorizon = smoothstep(-0.02, 0.04, dir.z);
    // (The glow around the sun is brighter where the display has room for it, as the sun is: half of the sun's own gain. The sky that surfaces mirror and are lit by is baked
    // without this, so the light does not change with the display.)
    color += sunHue() * (sunGlowShape(dir) * glowScale * (lightGain(0.5) - 1.0));

    // The stars: hidden by daylight, and thinning out toward the horizon.
    float starLight = globals.skyParams.z;
    if (starLight > 0.001 && dir.z > 0.0)
    {
        color += stars(dir, pixel) * (starLight * smoothstep(0.0, 0.15, dir.z) * lightGain(0.5));
    }

    // A faint glow around the moon at night.
    float moonLit = 0.5 - 0.5 * dot(sun, toMoon);
    color += globals.moonColor.rgb * float3(0.5, 0.6, 0.85) * (0.1 * moonLit * pow(saturate(dot(dir, toMoon)), 60.0) * (1.0 - sunShows()) * aboveHorizon);

    if (globals.waterParams.w > 0.5)
    {
        return color;
    }
    return skyBodiesOver(color, dir, pixel, gain, 1.0);
}

float3 skyColorAt(float3 dir, float pixel, float gain)
{
    return skyColorAt(dir, pixel, gain, 1.0);
}

// ---- The air. Haze that thickens with distance and is thicker near the ground, a mist that lies low at sunrise and sunset,
// and the sun's light in it, which shows as shafts where clouds and mountains shade some of the air. ----

static const float MIST_HEIGHT = 40.0;         // the mist thins out by a factor of e over this many blocks of height
static const float MIST_THICKNESS = 0.0033;    // how thick the mist is at height 0, at its thickest (per block)

// How much of the mist there is now: the sun low (and below the horizon) brings it.
float mistAmount()
{
    return globals.airParams.w * (1.0 - smoothstep(0.0, 0.3, globals.sunDirection.z)) * MIST_THICKNESS;
}

// How thick the air is at a height, per block.
float airDensity(float height)
{
    return globals.airParams.y * exp(-height * globals.airParams.z) + mistAmount() * exp(-height / MIST_HEIGHT);
}

// The optical depth of a layer whose density is atZero * exp(-falloff * z) along a straight stretch that goes from height ze to height zp
// and is `dist` long (a level stretch is just dist times the density).
float layerDepth(float atZero, float falloff, float ze, float zp, float dist)
{
    float kdz = clamp(falloff * (zp - ze), -60.0, 60.0);
    float f = abs(kdz) < 1e-3 ? 1.0 - 0.5 * kdz : (1.0 - exp(-kdz)) / kdz;
    return atZero * exp(-falloff * ze) * dist * f;
}

// The optical depth of the air along a straight stretch from height ze to height zp.
float airDepth(float ze, float zp, float dist)
{
    return layerDepth(globals.airParams.y, globals.airParams.z, ze, zp, dist) +
           layerDepth(mistAmount(), 1.0 / MIST_HEIGHT, ze, zp, dist);
}

// The optical depth of the air between two points: how much of the light is lost on the way. In a reflection of the terrain the
// camera is on the other side of the water's plane, and what is under the plane stands for what is above it: the light really
// crosses the air of the way to the plane and back up, which is the way the mirrored one goes folded over.
float airOpticalDepth(float3 eye, float3 target)
{
    float dist = length(target - eye);
    float plane = globals.mirrorClip.y;
    if (globals.mirrorClip.x > 0.5 && eye.z < plane && target.z > plane)
    {
        float share = (plane - eye.z) / (target.z - eye.z); // how much of the way is under the plane
        return airDepth(2.0 * plane - eye.z, plane, dist * share) + airDepth(plane, target.z, dist * (1.0 - share));
    }
    return airDepth(eye.z, target.z, dist);
}

// A point of the way of a reflection folded over the water's plane, to where the light really is.
float3 airPoint(float3 p)
{
    float plane = globals.mirrorClip.y;
    if (globals.mirrorClip.x > 0.5 && p.z < plane)
    {
        p.z = 2.0 * plane - p.z;
    }
    return p;
}

// How much of the sun's light reaches a point in the air, from 0 to 1: through the clouds, and past the shadows of the terrain
// (the shadow map only reaches so far: beyond it the light is taken to get through).
float sunReaching(float3 p)
{
    float light = cloudSunTransmittance(p, globals.sunDirection.xyz);
#ifdef RAY_TRACING
    if (globals.rayTracingParams.x > 0.5)
    {
        // (A ray from the point of the air to the sun, where the structure reaches: beyond it the light is taken to get through, as beyond the shadow map.)
        return light * (rayBlocked(p, globals.sunDirection.xyz, globals.rayTracingParams.w) ? 0.0 : 1.0);
    }
#endif
    if (globals.shadowParams.w > 0.5)
    {
        float4 clip = mul(globals.sunViewProj, float4(p, 1.0));
        float3 coord = float3(clip.xy * 0.5 + 0.5, clip.z - globals.shadowParams.z);
        if (coord.x > 0.0 && coord.x < 1.0 && coord.y > 0.0 && coord.y < 1.0 && coord.z > 0.0 && coord.z < 1.0)
        {
            light *= shadowMap.SampleCmpLevelZero(coord.xy, coord.z);
        }
    }
    return light;
}

// ---- The shafts of light. The share of the air's light that the sun reaches is worked out once a frame, for the air along a grid of
// rays through the picture and a series of distances along each (airmap.slang), and every pixel reads its own out of that. ----

static const int AIR_MAP_WIDTH = 160;   // the rays across the picture; it must match AirMap.cpp
static const int AIR_MAP_HEIGHT = 90;   // and down
static const int AIR_MAP_DEPTH = 48;    // how many distances along each ray
static const float AIR_MAP_NEAR = 12.0; // where the first of them ends; each is 12% farther than the one before, out to shaftParams.z

// How far along a ray the distance number `slice` (0 to AIR_MAP_DEPTH) is.
float airMapDistance(float slice)
{
    return AIR_MAP_NEAR * pow(globals.shaftParams.z / AIR_MAP_NEAR, slice / float(AIR_MAP_DEPTH));
}

#ifndef AIR_MAP_BAKE
// Set 0 binding 4: the share of the air's scattering that the sun reaches, up to each distance (red), for each ray (a layer for each
// distance).
[[vk::binding(4, 0)]] Sampler2DArray airMap;

// The share of the air's scattering that the sun reaches along the way from the eye to a distance `dist` along the ray through the
// pixel: 1 when none of the sun's light is blocked, less where the shadows of clouds and mountains fall on the air.
float litAirShare(float2 pixel, float dist)
{
    float2 uv = pixel * globals.mirrorParams.yz;
    // Each layer holds the share up to the end of its distance, so a distance is between the layers before and after it.
    float slice = log(max(dist, AIR_MAP_NEAR) / AIR_MAP_NEAR) / log(globals.shaftParams.z / AIR_MAP_NEAR) * float(AIR_MAP_DEPTH);
    float layer = clamp(slice - 1.0, 0.0, float(AIR_MAP_DEPTH - 1));
    float below = floor(layer);
    float above = min(below + 1.0, float(AIR_MAP_DEPTH - 1));
    float a = airMap.SampleLevel(float3(uv, below), 0.0).r;
    float b = airMap.SampleLevel(float3(uv, above), 0.0).r;
    return lerp(a, b, layer - below);
}

// A surface seen through the air: `color` is what it looks like up close, and this is what the air between it and the eye makes of it:
// dimmed by the distance, and lit by the color of the air and by the sun. With `shafts`, the sun's light in the air is worked out with
// the shadows that fall on it.
float3 throughAir(float3 color, float3 eye, float3 target, float2 pixel, bool shafts)
{
    float3 toTarget = target - eye;
    float dist = length(toTarget);
    float3 dir = toTarget / max(dist, 1e-3);
    float depth = airOpticalDepth(eye, target);
    if (depth < 0.003)
    {
        return color;
    }
    float transmittance = exp(-depth);
    float lit = 1.0 - transmittance;
    float ambient = 1.0;
    if (shafts && globals.shaftParams.x > 0.0 && sunShows() > 0.01 && depth > 0.03)
    {
        // The share of the air's scattering that the sun reaches, made more or less contrasty by the shafts' strength.
        float share = litAirShare(pixel, dist);
        lit *= clamp(1.0 + (share - 1.0) * globals.shaftParams.x, 0.0, 1.0);
        // The sun's glow is a cone around the sun, so its shafts show mostly looking that way; the air the sun doesn't reach is
        // also darker in its own right, which shows from any side.
        ambient = lerp(1.0, lerp(0.65, 1.0, share), saturate(globals.shaftParams.x));
    }
    return color * transmittance + skyBase(dir) * ((1.0 - transmittance) * ambient) + sunHue() * (sunGlowShape(dir) * lit);
}

// How much of the sun's glow in the sky in a direction is there: the air below the clouds and behind the mountains that the sun
// doesn't reach doesn't scatter it, which is what makes the shafts of light seen against the sky. 1 without shafts.
float airSunShare(float3 eye, float3 dir, float2 pixel)
{
    if (globals.airParams.x < 0.5 || globals.shaftParams.x <= 0.0 || dir.z < -0.02 || sunShows() < 0.01)
    {
        return 1.0;
    }
    float dist = globals.shaftParams.z;
    float depth = airOpticalDepth(eye, eye + dir * dist);
    if (depth < 0.03)
    {
        return 1.0;
    }
    float transmittance = exp(-depth);
    float share = litAirShare(pixel, dist);
    // The stretch that was worked out scatters what it lit; what lies beyond it is taken to be lit.
    float lit = share * (1.0 - transmittance) + transmittance;
    return saturate(1.0 - (1.0 - lit) * globals.shaftParams.x);
}
#endif

// ---- Surfaces lit as materials (a metallic-roughness BRDF), for the models and for the world. ----

static const float PI = 3.14159265;

// The share of light a surface mirrors, from f0 (head on) to all of it (at a grazing angle).
float3 fresnelSchlick(float3 f0, float cosine)
{
    return f0 + (1.0 - f0) * pow(1.0 - cosine, 5.0);
}

// How many of a rough surface's tiny facets face the half vector (GGX).
float distributionGGX(float NdotH, float a2)
{
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}

// How many of them are hidden from the light or the eye by their neighbours (Smith, height correlated), over 4 N.L N.V.
float visibilitySmith(float NdotL, float NdotV, float a2)
{
    float v = NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2);
    float l = NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2);
    return 0.5 / max(v + l, 1e-5);
}

// What a surface mirrors of the whole sky together, given how rough it is and how head on it is seen (a fit to the integral, Karis).
float3 environmentBrdf(float3 f0, float roughness, float NdotV)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

// What is mirrored in a direction: the sky above the horizon and the ground below it, blurred as the surface gets rougher.
float3 environmentAt(float3 dir, float roughness)
{
    // (Read from the cube map that is baked once a frame, not worked out: the glows and the gradient cost a dozen powers and exponentials, and the blur of a rough
    // surface is a lot of them.)
    return skyEnvironment(dir, roughness);
}

// The frame of a surface's normal map from how the position and the texture coordinates change between neighbouring pixels (a model without tangents): the
// directions along u (right in the picture) and up the picture, which is against v, so that a mirrored picture still bends the normal the right way. `normal` is the
// surface's own normal. Gives false when the coordinates do not change (a degenerate triangle): the normal map is then left out.
bool normalMapFrame(float3 position, float2 texCoord, float3 normal, out float3 tangent, out float3 bitangent)
{
    float3 position1 = ddx(position);
    float3 position2 = ddy(position);
    float2 uv1 = ddx(texCoord);
    float2 uv2 = ddy(texCoord);
    float determinant = uv1.x * uv2.y - uv2.x * uv1.y;
    tangent = float3(1.0, 0.0, 0.0);
    bitangent = float3(0.0, 1.0, 0.0);
    if (abs(determinant) <= 1e-12)
    {
        return false;
    }
    float3 alongU = (position1 * uv2.y - position2 * uv1.y) / determinant;
    float3 alongV = (position2 * uv1.x - position1 * uv2.x) / determinant;
    alongU = alongU - normal * dot(normal, alongU);
    alongV = alongV - normal * dot(normal, alongV);
    if (dot(alongU, alongU) <= 1e-20 || dot(alongV, alongV) <= 1e-20)
    {
        return false;
    }
    tangent = normalize(alongU);
    bitangent = -normalize(alongV);
    return true;
}

// A rougher surface where its normal changes quickly from pixel to pixel (a bumpy normal map seen from far away): the highlights that would shimmer, because
// they are smaller than a pixel, are spread out instead (Kaplanyan and Tokuyoshi's specular antialiasing). Takes and gives alpha squared.
float specularAntialiasing(float a2, float3 normal)
{
    float3 dndx = ddx(normal);
    float3 dndy = ddy(normal);
    float variance = 0.25 * (dot(dndx, dndx) + dot(dndy, dndy));
    return saturate(a2 + min(2.0 * variance, 0.18));
}

// A color that is brighter than the picture can hold (the sun's shine in a smooth surface, a glowing part) is brought down toward the most it holds instead of cut off, by its
// brightest channel, so that its hue stays: what is under the knee is left alone. On an SDR display that is white (1) from 0.85 up; in the HDR mode (displayParams) it is what the
// monitor has room for, from white up, so what is under white is the same picture as on SDR and the highlights are not squeezed into the last bit of it.
float3 softClip(float3 color)
{
    float knee = globals.displayParams.z;
    float ceiling = globals.displayParams.y;
    float peak = max(color.r, max(color.g, color.b));
    if (peak <= knee)
    {
        return color;
    }
    if (ceiling <= knee)
    {
        return min(color, float3(ceiling, ceiling, ceiling)); // (no room above the knee: cut off there, each channel as the 8-bit picture of an SDR display does)
    }
    float t = (peak - knee) / (ceiling - knee);
    float compressed = knee + (ceiling - knee) * t / (1.0 + t);
    return color * (compressed / peak);
}

// What a surface's shader does last in the HDR mode: what is brighter than the picture holds is brought down toward its ceiling, so that one very bright sample (a mirrored sun, a
// lamp's shine close up) does not carry a whole pixel with it when the samples of an edge are averaged. On an SDR display nothing: the 8-bit picture cuts it off as it is written.
float3 capHighlights(float3 color)
{
    return globals.displayParams.w > 0.5 ? softClip(color) : color;
}

// ---- The lamps (see PointLight in the C++ code): lights that shine from a point and fade out to nothing at their radius. ----

static const int MAX_POINT_LIGHTS = 32;
// A ray to a lamp stops this far short of it, so that the lamp's own bulb and fitting do not shadow what the lamp lights.
static const float LAMP_BODY = 0.35;

// How much of a lamp's light is left at a distance: it falls with the square of the distance (the distance plus a block, so that the light does not blow up next to the
// lamp), and is brought down to nothing at the radius by a smooth window, so that where a lamp stops reaching there is no edge.
float lampFalloff(float distanceSquared, float radius)
{
    float x = distanceSquared / (radius * radius);
    float window = saturate(1.0 - x * x);
    return window * window / (distanceSquared + 1.0);
}

// The light of the lamps at a surface point. `normal` is the one the surface is shaded with, `geometric` the surface's own (a ray to a lamp starts out of it, and a
// lamp behind it does not light it), `toEye` the unit vector from the point to the eye. `diffuse` is the light a surface that scatters it takes in, to be multiplied with
// the surface's color; `specular` is what a shiny one throws back to the eye (with the Fresnel and the shape of the GGX lobe worked out, for the f0 and the alpha
// squared given; left out, as zero, when `shiny` is false). The nearest lamps (lightParams.y of them) are blocked by whatever is in the way, when rays are traced.
void lampLight(float3 position, float3 normal, float3 geometric, float3 toEye, float3 f0, float a2, bool shiny, out float3 diffuse, out float3 specular)
{
    diffuse = float3(0.0, 0.0, 0.0);
    specular = float3(0.0, 0.0, 0.0);
    int count = int(globals.lightParams.x + 0.5);
    int shadowed = int(globals.lightParams.y + 0.5);
    float NdotV = max(dot(normal, toEye), 1e-3);
    for (int i = 0; i < MAX_POINT_LIGHTS; ++i)
    {
        if (i >= count)
        {
            break;
        }
        float4 lamp = globals.lightPositions[i];
        float3 toLamp = lamp.xyz - position;
        float distanceSquared = dot(toLamp, toLamp);
        if (distanceSquared >= lamp.w * lamp.w)
        {
            continue;
        }
        float distanceToLamp = sqrt(distanceSquared);
        float3 toward = toLamp / max(distanceToLamp, 1e-4);
        float NdotL = dot(normal, toward);
        if (NdotL <= 0.0 || dot(geometric, toward) <= 0.0)
        {
            continue;
        }
#ifdef RAY_TRACING
        if (i < shadowed && distanceToLamp > LAMP_BODY + 0.05)
        {
            if (rayBlocked(position + geometric * 0.03, toward, distanceToLamp - LAMP_BODY))
            {
                continue;
            }
        }
#endif
        float3 radiance = globals.lightColors[i].rgb * (lampFalloff(distanceSquared, lamp.w) * NdotL);
        diffuse += radiance;
        if (shiny)
        {
            float3 H = normalize(toEye + toward);
            float NdotH = saturate(dot(normal, H));
            float VdotH = saturate(dot(toEye, H));
            specular += fresnelSchlick(f0, VdotH) * (distributionGGX(NdotH, a2) * visibilitySmith(NdotL, NdotV, a2) * PI) * radiance;
        }
    }
}

// How many radii of a lamp the shine it throws on water or ice goes on for. A lamp's radius is as far as its light is worked out for a surface that scatters it (the world is
// not lit beyond it), but a smooth surface throws the lamp's image to an eye that is far from the lamp: the bright path on the sea that leads to a lamp is seen from where the
// lamp does not light the water at all (the point that mirrors a lamp to an eye 40 blocks away is 25 blocks from it when the eye is as high as the lamp).
static const float LAMP_GLINT_REACH = 3.0;
// The bulb's size, in blocks: a lamp is not a point, so the shine of a smooth surface is not an infinitely small spot (it widens the lobe in proportion to how big the bulb is
// to the surface point, which keeps the glint from being a one pixel sparkle where the ripples line up).
static const float LAMP_BULB_RADIUS = 0.3;

// The lamps' image in a smooth surface (the top of water, or ice): the shine of every lamp the surface can mirror to the eye, by the surface's own normal (the ripples), with the
// Fresnel term and the GGX lobe of `roughness`. It is what the surface *adds* to what it already shows (a light's mirror image: the sky and the world's are mixed in by the caller);
// `f0` is the surface's reflectance head on (0.02 for water, 0.04 for ice). The nearest lamps (lightParams.y) are blocked by whatever is in the way, when rays are traced.
float3 lampGlint(float3 position, float3 normal, float3 toEye, float f0, float roughness)
{
    float3 glint = float3(0.0, 0.0, 0.0);
    int count = int(globals.lightParams.x + 0.5);
    int shadowed = int(globals.lightParams.y + 0.5);
    float NdotV = max(dot(normal, toEye), 1e-3);
    float alpha0 = roughness * roughness;
    for (int i = 0; i < MAX_POINT_LIGHTS; ++i)
    {
        if (i >= count)
        {
            break;
        }
        float4 lamp = globals.lightPositions[i];
        float reach = lamp.w * LAMP_GLINT_REACH;
        float3 toLamp = lamp.xyz - position;
        float distanceSquared = dot(toLamp, toLamp);
        if (distanceSquared >= reach * reach)
        {
            continue;
        }
        float distanceToLamp = sqrt(distanceSquared);
        float3 toward = toLamp / max(distanceToLamp, 1e-4);
        float NdotL = dot(normal, toward);
        // (a lamp that is not above the surface is not mirrored by its top)
        if (NdotL <= 0.0 || toward.z <= 0.02)
        {
            continue;
        }
        // The bulb's size widens the lobe, and the energy it spreads over is kept (Karis' normalization for a sphere light).
        float alpha = saturate(alpha0 + LAMP_BULB_RADIUS / (2.0 * max(distanceToLamp, 1.0)));
        float spread = alpha0 / alpha;
        float a2 = alpha * alpha;
        float3 H = normalize(toEye + toward);
        float NdotH = saturate(dot(normal, H));
        float VdotH = saturate(dot(toEye, H));
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - VdotH, 5.0);
        float lobe = distributionGGX(NdotH, a2) * visibilitySmith(NdotL, NdotV, a2) * (PI * spread * spread);
        float3 shine = globals.lightColors[i].rgb * (lampFalloff(distanceSquared, reach) * NdotL * fresnel * lobe);
        // (Most of the water is far from the path of a lamp's image, where there is nothing to see: a ray to the lamp is for the pixels that show it.)
        if (max(shine.r, max(shine.g, shine.b)) < 0.003)
        {
            continue;
        }
#ifdef RAY_TRACING
        if (i < shadowed && distanceToLamp > LAMP_BODY + 0.05)
        {
            if (rayBlocked(position + float3(0.0, 0.0, 0.03), toward, distanceToLamp - LAMP_BODY))
            {
                continue;
            }
        }
#endif
        glint += shine;
    }
    return glint;
}
