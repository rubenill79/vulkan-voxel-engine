// The rain and the snow: drops and flakes that stay where they are in the world as the camera moves. Each is a little quad (a thin streak
// along the way a drop falls, or a square flake facing the camera) made by the shader from the vertex and instance numbers.
//
// They are in boxes around where the camera looks: each drop has a random place in its box, and of all the copies of it a box apart
// the one nearest where the camera looks is drawn, so the box moves with the camera but the drops don't. Boxes of a few sizes cover the
// near and the far: each is drawn where it suits how far away the camera is, with drops the bigger the bigger the box, so that there
// are drops to see from close by and from high above. A drop falls from the bottom of the clouds to the ground and starts again, and
// only where a front brings rain (weatherPrecipitation) is it drawn at all.
//
// The last boxes are the snow in the air around the camera itself: cubes of it, one inside the other, that go with the camera, their flakes
// as big in the world as flakes are (bigger in the bigger cubes, which are seen from further away), so that the near ones are big on the
// screen and the far ones small. That is what makes a thick snow look thick: the air in front of the camera is full of it, near and far.
#include "common.slang"

static const int BOXES = 6;        // how many boxes there are (Renderer.cpp has the same number): three sizes, and three of snow around the camera
static const int PER_BOX = 48000;  // how many drops each has (the same)
static const float BOX_SIZES[6] = { 40.0, 160.0, 640.0, 24.0, 48.0, 96.0 };
static const int NEAR_BOX = 3;     // the first of the boxes around the camera
static const float NEAR_FLAKE = 0.0019; // how big a flake around the camera is, for each block of its cube's size

static const float2 CORNERS[6] = { float2(0.0, 0.0), float2(1.0, 0.0), float2(1.0, 1.0), float2(0.0, 0.0), float2(1.0, 1.0), float2(0.0, 1.0) };

static const float RAIN_SPEED = 28.0; // blocks a second
static const float SNOW_SPEED = 2.5;
static const float FLAKE_PIXELS = 2.5; // how big a flake looks, in pixels, near or far

struct PrecipOutput
{
    float4 pos : SV_Position;
    float2 uv;                         // where on the quad: x across it, y along it
    nointerpolation float alpha;
    nointerpolation float snow;        // 1 for a flake, 0 for a drop
};

// A random number from 0 to 1 for a drop, one for each `which`.
float dropRandom(float index, float box, float which)
{
    return hash21(float2(index * 0.7317 + which * 131.7, box * 91.3 + which * 17.9));
}

// How much of a flake is seen through the air between it and the camera: in a whiteout the far ones are lost in it.
float flakeSeen(float3 eye, float3 position)
{
    return globals.airParams.x > 0.5 ? exp(-airOpticalDepth(eye, position)) : 1.0;
}

// The snow around the camera: one flake of the near box, or nothing.
PrecipOutput nearFlake(uint vertexIndex, float index, uint boxIndex, PrecipOutput output)
{
    float box = float(boxIndex);
    float NEAR_SIZE = BOX_SIZES[boxIndex];
    float3 eye = globals.cameraPosition.xyz;
    float4 climate = weatherClimateAt(eye.xy);
    float top = globals.weatherParams.w;
    // Only below the clouds, and above the ground.
    float below = 1.0 - smoothstep(top - 10.0, top, eye.z);
    if (below <= 0.0 || eye.z < climate.z - 2.0)
    {
        return output;
    }
    if (dropRandom(index, box, 5.0) >= weatherSnow(climate, weatherByHand(eye.xy)))
    {
        return output; // (a drop: the rain has no near box)
    }

    // A place in a cube around the camera, carried by the wind and falling, the copy of it nearest the camera (on every side).
    float time = globals.cloudParams.x;
    float speed = SNOW_SPEED * (0.6 + 0.8 * dropRandom(index, box, 6.0));
    float3 start = float3(dropRandom(index, box, 1.0), dropRandom(index, box, 2.0), dropRandom(index, box, 3.0)) * NEAR_SIZE;
    float3 moved = start + float3(globals.cloudLayout.zw * 0.5, -speed) * time;
    float3 world = moved + NEAR_SIZE * round((eye - moved) / NEAR_SIZE);
    float phase = dropRandom(index, box, 7.0) * 6.2831853;
    world.xy += 0.7 * float2(sin(time * 1.1 + phase), cos(time * 0.8 + phase * 1.7));

    // Faded where the cube wraps round, right at the camera, under the ground and in the clouds; and by how hard it snows there.
    float3 away = abs(world - eye) / (0.5 * NEAR_SIZE);
    // (A bigger cube's flakes, which are bigger, stay out of the middle, which the smaller cube fills.)
    float inner = boxIndex == uint(NEAR_BOX) ? 1.5 : 0.22 * NEAR_SIZE;
    float fade = (1.0 - smoothstep(0.6, 1.0, max(away.x, max(away.y, away.z)))) * smoothstep(inner, inner * 1.6, distance(world, eye));
    fade *= below * smoothstep(climate.z - 1.0, climate.z + 1.0, world.z) * (1.0 - smoothstep(top - 15.0, top, world.z));
    float scale = globals.weatherView.w;
    float share = scale <= 1.0 ? scale / 4.0 : 1.0 / 4.0 + (scale - 1.0) * 0.75;
    float amount = weatherPrecipitation(world.xy) * share;
    fade *= saturate((amount - dropRandom(index, box, 4.0)) / 0.15);
    if (fade <= 0.001)
    {
        return output;
    }

    float2 corner = CORNERS[vertexIndex];
    float flake = NEAR_FLAKE * NEAR_SIZE * (1.0 + 0.4 * max(scale - 1.0, 0.0)) * (0.7 + 0.6 * dropRandom(index, box, 9.0));
    float3 right = normalize(globals.cameraRight.xyz);
    float3 up = normalize(globals.cameraUp.xyz);
    float3 position = world + (right * (corner.x - 0.5) + up * (corner.y - 0.5)) * flake;
    output.pos = mul(globals.proj, mul(globals.view, float4(position, 1.0)));
    output.uv = corner;
    output.alpha = fade * flakeSeen(eye, position);
    output.snow = 1.0;
    return output;
}

// How much a box is drawn, when the camera is `view` blocks from what it looks at: the most when the box is about as big as what is seen.
float boxWeight(float size, float view)
{
    float x = log2(size / max(view * 2.0, 16.0));
    return saturate(1.3 - abs(x) / 1.2);
}

[shader("vertex")]
PrecipOutput precipVertMain(uint vertexIndex : SV_VertexID, uint instanceIndex : SV_InstanceID)
{
    PrecipOutput output;
    output.pos = float4(2.0, 2.0, 2.0, 1.0); // (out of the picture: a drop that isn't drawn)
    output.uv = float2(0.0, 0.0);
    output.alpha = 0.0;
    output.snow = 0.0;

    uint boxIndex = instanceIndex / uint(PER_BOX);
    float box = float(boxIndex);
    float index = float(instanceIndex % uint(PER_BOX));
    if (boxIndex >= uint(NEAR_BOX))
    {
        return nearFlake(vertexIndex, index, boxIndex, output);
    }
    float size = BOX_SIZES[boxIndex];
    float3 eye = globals.cameraPosition.xyz;
    // The boxes are around the middle of the way from the camera to where it looks (over the ground), and as big as twice that way: the
    // air in front of the camera is in them, and so is the ground it looks at.
    float2 target = globals.weatherView.xy;
    float view = distance(eye, float3(target, weatherClimateAt(target).z));
    float2 focus = lerp(target, eye.xy, 0.5);
    float weight = boxWeight(size, view);
    if (weight <= 0.0)
    {
        return output;
    }

    // Where it is: its place in the box, carried along by the wind, the copy of it nearest where the camera looks; and how far down it has
    // fallen from the clouds, over and over. Whether it is a flake or a drop is the climate's where it would be as a flake (so both can be
    // in view, in different lands, and it only changes where the box wraps round, which is faded out); a flake is carried by the wind more,
    // falls more slowly and sways.
    float time = globals.cloudParams.x;
    float2 start = float2(dropRandom(index, box, 1.0), dropRandom(index, box, 2.0)) * size;
    float2 asFlake = start + globals.cloudLayout.zw * 0.5 * time;
    asFlake += size * round((focus - asFlake) / size);
    bool isSnow = dropRandom(index, box, 5.0) < weatherSnow(weatherClimateAt(asFlake), weatherByHand(asFlake));
    float2 place = asFlake;
    if (!isSnow)
    {
        place = start + globals.cloudLayout.zw * 0.15 * time;
        place += size * round((focus - place) / size);
    }
    float2 wind = globals.cloudLayout.zw * (isSnow ? 0.5 : 0.15);
    float speed = isSnow ? SNOW_SPEED * (0.6 + 0.8 * dropRandom(index, box, 6.0)) : RAIN_SPEED * (0.8 + 0.4 * dropRandom(index, box, 6.0));
    float4 climate = weatherClimateAt(place);
    // (A flake falls to just below the ground, a drop to well below it: a flake's fall is so slow that most of it would be hidden.)
    float bottom = climate.z - (isSnow ? 8.0 : 30.0);
    float top = max(globals.weatherParams.w, bottom + 10.0);
    float span = top - bottom;
    float height = top - fmod(dropRandom(index, box, 3.0) * span + speed * time, span);
    float3 world = float3(place, height);
    if (isSnow)
    {
        float phase = dropRandom(index, box, 7.0) * 6.2831853;
        world.xy += 0.7 * float2(sin(time * 1.1 + phase), cos(time * 0.8 + phase * 1.7));
    }

    // Faded at the box's edges (where it wraps round) and out of the clouds; and only where a front brings rain or snow, more of them the
    // harder it falls (fading in and out as it gets harder and lighter, rather than coming and going at once). There are fewer flakes than
    // drops.
    float edge = max(abs(place.x - focus.x), abs(place.y - focus.y)) / (0.5 * size);
    float fade = (1.0 - smoothstep(0.55, 1.0, edge)) * (1.0 - smoothstep(top - 15.0, top, height));
    // How many of the drops fall, by the amounts set in the menu: at the usual (1) a sixth of them (and a quarter of the flakes), and all of
    // them at the most (2), which also makes each bigger and show more: the worst there is.
    float scale = isSnow ? globals.weatherView.w : globals.weatherView.z;
    float usual = isSnow ? 1.0 / 4.0 : 1.0 / 6.0;
    float share = scale <= 1.0 ? scale * usual : usual + (scale - 1.0) * (1.0 - usual);
    float amount = weatherPrecipitation(place) * share;
    float chance = dropRandom(index, box, 4.0);
    fade *= saturate((amount - chance) / 0.15) * sqrt(max(scale, 1.0));
    if (fade <= 0.001)
    {
        return output;
    }

    float2 corner = CORNERS[vertexIndex];
    float3 position;
    if (isSnow)
    {
        // A square flake, facing the camera, as big on the screen near as far.
        float pixelAngle = 2.0 * length(globals.cameraUp.xyz) * globals.mirrorParams.z;
        float flake = distance(world, eye) * pixelAngle * FLAKE_PIXELS * (1.0 + 1.2 * max(scale - 1.0, 0.0));
        // (The ones close to the camera are the near box's: here they would be specks.)
        fade *= smoothstep(8.0, 16.0, distance(world, eye));
        float3 right = normalize(globals.cameraRight.xyz);
        float3 up = normalize(globals.cameraUp.xyz);
        position = world + (right * (corner.x - 0.5) + up * (corner.y - 0.5)) * flake;
    }
    else
    {
        // A thin streak along the way it falls, turned to face the camera.
        float3 falling = normalize(float3(wind, -speed));
        float streak = 0.5 + size * 0.012;
        float width = (0.015 + size * 0.0006) * (1.0 + 0.5 * max(scale - 1.0, 0.0));
        float3 toDrop = normalize(world - eye);
        float3 side = normalize(cross(falling, toDrop)) * width;
        position = world - falling * (streak * corner.y) + side * (corner.x - 0.5);
        // (Seen from above, along the way it falls, a streak is foreshortened to a dot, which looks like snow: it fades out there.)
        fade *= smoothstep(0.35, 0.75, length(cross(falling, toDrop)));
        // (A drop a few blocks from the camera would be a thick pillar across the picture.)
        fade *= smoothstep(4.0, 10.0, distance(world, eye));
    }
    output.pos = mul(globals.proj, mul(globals.view, float4(position, 1.0)));
    output.uv = corner;
    // How much a box suits the camera's distance says how many of its flakes are drawn, not how faint they are: each is drawn whole, and the
    // ones a box leaves out fade away over a little of its weight (a zoom brings them in and out gradually). (A drop is fainter instead: rain
    // is streaks, which show at any strength.)
    float kept = saturate((weight * 1.4 - dropRandom(index, box, 8.0)) / 0.2);
    output.alpha = (isSnow ? kept * flakeSeen(eye, position) : weight) * fade;
    output.snow = isSnow ? 1.0 : 0.0;
    return output;
}

[shader("fragment")]
float4 precipFragMain(PrecipOutput input) : SV_TARGET
{
    // Lit by the sky and a little by the sun: grey-blue streaks, fainter toward their tails, and white flakes.
    float3 light = globals.ambientColor.rgb * 1.6 + globals.sunColor.rgb * 0.5;
    if (input.snow > 0.5)
    {
        // Soft at the edges, so that a flake of a few pixels doesn't shimmer. White whatever the grey of the day (snow stays white under an
        // overcast sky), and dim only when the light is: at night.
        float2 fromMiddle = abs(input.uv - 0.5) * 2.0;
        float soft = 1.0 - smoothstep(0.75, 1.0, max(fromMiddle.x, fromMiddle.y));
        float luminance = dot(light, float3(0.2126, 0.7152, 0.0722));
        return float4(float3(0.93, 0.96, 1.0) * saturate(0.3 + 1.2 * luminance), saturate(input.alpha * 0.95 * soft));
    }
    float across = 1.0 - abs(input.uv.x - 0.5) * 2.0;
    float along = 1.0 - input.uv.y * 0.7;
    return float4(light * float3(0.8, 0.86, 0.95), input.alpha * 0.5 * across * along);
}
