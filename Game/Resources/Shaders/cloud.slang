// The clouds: a few huge horizontal sheets, one above the other, each shaded from layered noise as it is drawn. They
// follow the camera around (a sheet is a quad over it, reaching far past the horizon), and the pattern is looked up by
// world position, so the clouds stay put in the world while the sheet slides about, and drift with the wind.
// Drawn after everything else in the scene with the alpha blended, the sheet farthest from the camera first, so that
// from high up they lie over the ground with gaps to see it through, and from below they are in the sky.
//
// Soft clouds are flat: the sheet's own pixel is shaded. Blocky clouds are slabs made of columns of a square each, of
// different heights: the sheet's quad only says which pixels to work on, and each of them follows its ray through the
// columns to the first one it meets, so the tops, the sides and the undersides of the clouds are all seen, from wherever
// the camera is. The pattern itself (and the shadows the clouds cast, in scene.slang) is in common.slang.
#include "common.slang"

struct CloudInput
{
    // xy: which corner of the sheet, from -1 to 1; z: which sheet, counting up from the lowest.
    [[vk::location(0)]] float3 inCorner;
};

struct CloudVertexOutput
{
    float4 pos : SV_Position;
    float3 world;
    nointerpolation float sheet;
};

// How far a sheet reaches from under the camera; well past the far plane.
static const float SHEET_EXTENT = 30000.0;

// The most squares a ray is followed through before it is taken to have found nothing.
static const int CLOUD_STEPS = 40;

[shader("vertex")]
CloudVertexOutput cloudVertMain(CloudInput input)
{
    // A blocky cloud's quad is at the top of the slab: every ray that can meet the slab from above or from below crosses it.
    float bottom = globals.cloudLayout.x + input.inCorner.z * globals.cloudLayout.y;
    float height = globals.cloudParams.z > 0.5 ? bottom + globals.cloudShape.x * (1.0 + globals.cloudShape.y) : bottom;
    float3 world = float3(globals.cameraPosition.xy + input.inCorner.xy * SHEET_EXTENT, height);
    CloudVertexOutput output;
    output.pos = mul(globals.proj, mul(globals.view, float4(world, 1.0)));
    output.world = world;
    output.sheet = input.inCorner.z;
    return output;
}

// The first column of a blocky sheet a ray meets, and what it looks like there: rgb the color, a the opacity (0 if the ray
// meets none). The ray runs from the camera through `through`.
float4 traceBlockyCloud(float3 through, float sheet)
{
    float3 eye = globals.cameraPosition.xyz;
    float3 dir = normalize(through - eye);
    float thickness = globals.cloudShape.x;
    float variation = globals.cloudShape.y;
    float bottom = globals.cloudLayout.x + sheet * globals.cloudLayout.y;
    float highest = bottom + thickness * (1.0 + variation);

    // The part of the ray that is between the lowest and the highest a column can be, and no farther than clouds are seen.
    float tEnter = 0.0;
    float tExit = 1.0e9;
    if (abs(dir.z) < 1.0e-4)
    {
        if (eye.z < bottom || eye.z > highest)
        {
            return float4(0.0, 0.0, 0.0, 0.0);
        }
    }
    else
    {
        float tBottom = (bottom - eye.z) / dir.z;
        float tHighest = (highest - eye.z) / dir.z;
        tEnter = max(min(tBottom, tHighest), 0.0);
        tExit = max(tBottom, tHighest);
    }
    float flatSpeed = length(dir.xy); // how far along the ground the ray goes for each unit of distance
    if (flatSpeed > 1.0e-4)
    {
        // (The squares are read from the picture, which only reaches so far; that is beyond where the clouds fade out.)
        tExit = min(tExit, min(globals.cloudMore.z, CLOUD_MAP_REACH) / flatSpeed);
    }
    if (tExit <= tEnter)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    // Follow the ray over the grid of squares (in the pattern's own place, which drifts with the wind), one square at a
    // time: the next one is whichever edge the ray reaches first.
    float2 p = eye.xy - cloudDrift(sheet) + dir.xy * tEnter;
    float2 cell = floor(p / CLOUD_CELL);
    float2 toward = float2(dir.x >= 0.0 ? 1.0 : -1.0, dir.y >= 0.0 ? 1.0 : -1.0);
    float2 safeDir = float2(abs(dir.x) < 1.0e-6 ? 1.0e-6 : dir.x, abs(dir.y) < 1.0e-6 ? 1.0e-6 : dir.y);
    float2 tDelta = abs(CLOUD_CELL / safeDir);
    float2 tNext = tEnter + ((cell + step(0.0, toward)) * CLOUD_CELL - p) / safeDir;
    float threshold = cloudThreshold();
    float t = tEnter;
    int enteredBy = -1; // which way the ray came into the square: 0 across x, 1 across y, -1 through the slab's top or bottom
    for (int i = 0; i < CLOUD_STEPS && t < tExit; ++i)
    {
        float tOut = min(min(tNext.x, tNext.y), tExit);
        if (cloudCellDensity(cell, sheet) > threshold)
        {
            // The column: from the bottom up to a height of its own.
            float columnTop = bottom + thickness * (1.0 - variation + 2.0 * variation * hash21(cell + 91.3 + 17.0 * sheet));
            float tLow = 0.0;
            float tHigh = 1.0e9;
            if (abs(dir.z) < 1.0e-4)
            {
                if (eye.z < bottom || eye.z > columnTop)
                {
                    tLow = 1.0;
                    tHigh = 0.0; // the ray runs level with the slab, outside this column
                }
            }
            else
            {
                float tBottom = (bottom - eye.z) / dir.z;
                float tTop = (columnTop - eye.z) / dir.z;
                tLow = min(tBottom, tTop);
                tHigh = max(tBottom, tTop);
            }
            float tHit = max(t, tLow);
            if (tHit <= min(tOut, tHigh))
            {
                // Found: which face was it through? The top or the bottom if the ray got into the column's height only
                // after getting into its square, and else the side it came in by.
                float3 normal;
                if (enteredBy < 0 || tLow > t)
                {
                    normal = float3(0.0, 0.0, dir.z > 0.0 ? -1.0 : 1.0);
                }
                else
                {
                    normal = enteredBy == 0 ? float3(-toward.x, 0.0, 0.0) : float3(0.0, -toward.y, 0.0);
                }

                // The top is lit most and the underside least, and the sides by how much they face the sun; a side is
                // darker toward the bottom of the column.
                float shade;
                if (normal.z > 0.5)
                {
                    shade = 1.0;
                }
                else if (normal.z < -0.5)
                {
                    shade = 0.62;
                }
                else
                {
                    float2 towardSun = flatDirection(globals.sunDirection.xy);
                    float hitHeight = eye.z + dir.z * tHit;
                    shade = (0.74 + 0.2 * saturate(dot(normal.xy, towardSun) * 0.5 + 0.5)) *
                            lerp(0.85, 1.0, saturate((hitHeight - bottom) / max(columnTop - bottom, 1.0)));
                }
                float3 color = cloudLightColor() * lerp(float3(0.66, 0.72, 0.88), float3(1.0, 1.0, 1.0), shade);

                // Far away the clouds thin out into the sky rather than ending at a line.
                float alpha = cloudSheetOpacity(sheet) *
                              (1.0 - smoothstep(globals.cloudMore.y, globals.cloudMore.z, flatSpeed * tHit));
                // Seen through the air like the rest (haze only: the shafts are for the ground and the sky).
                if (globals.airParams.x > 0.5)
                {
                    color = throughAir(color, eye, eye + dir * tHit, float2(0.0, 0.0), false);
                }
                return float4(color, alpha);
            }
        }

        if (tNext.x < tNext.y)
        {
            t = tNext.x;
            tNext.x += tDelta.x;
            cell.x += toward.x;
            enteredBy = 0;
        }
        else
        {
            t = tNext.y;
            tNext.y += tDelta.y;
            cell.y += toward.y;
            enteredBy = 1;
        }
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}

[shader("fragment")]
float4 cloudFragMain(CloudVertexOutput input) : SV_TARGET
{
    float sheet = input.sheet;

    if (globals.cloudParams.z > 0.5)
    {
        float4 found = traceBlockyCloud(input.world, sheet);
        if (found.a < 0.003)
        {
            discard;
        }
        return found;
    }

    float density = cloudDensityAt(input.world.xy, sheet);
    float alpha = cloudAlphaFromDensity(density);

    // Far away the clouds thin out into the sky rather than ending at a line. Where there is no cloud there is
    // nothing more to work out, which is much of the sky.
    float distanceFromCamera = length(input.world.xy - globals.cameraPosition.xy);
    alpha *= 1.0 - smoothstep(globals.cloudMore.y, globals.cloudMore.z, distanceFromCamera);
    alpha *= cloudSheetOpacity(sheet);
    if (alpha < 0.003)
    {
        discard;
    }

    // Which way is the sun, along the ground: the side of a cloud that faces it is brighter.
    float2 towardSun = flatDirection(globals.sunDirection.xy);
    if (dot(towardSun, towardSun) < 0.5)
    {
        towardSun = float2(1.0, 0.0);
    }

    // Compared with the density a little way toward the sun: thinner there means this is a sunlit edge.
    float towardDensity = cloudDensityAt(input.world.xy + towardSun * (0.06 * globals.cloudMore.x), sheet);
    float lit = saturate(0.78 + (density - towardDensity) * 3.0);

    // The clouds are white in daylight and dark at night, like the surfaces they hang over; the shaded parts are
    // bluish grey.
    float3 color = cloudLightColor() * lerp(float3(0.66, 0.72, 0.88), float3(1.0, 1.0, 1.0), lit);
    if (globals.cameraPosition.z < input.world.z)
    {
        color *= 0.8; // seen from below, the underside
    }
    if (globals.airParams.x > 0.5)
    {
        color = throughAir(color, globals.cameraPosition.xyz, input.world, float2(0.0, 0.0), false);
    }

    return float4(color, alpha);
}
