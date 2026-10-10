// The culling and the making of draw commands for the chunks' opaque meshes, on the GPU (see GpuDraws). The CPU keeps a table of the meshes (one entry
// for each mesh of a chunk that is drawn: the faces that look out, the parts that look into a region, the merged mesh for the shadow map) and a copy
// of the caves' search grid; each frame, one thread for each entry works out what World::cullRange() works out for the mesh on the CPU (is it in the
// camera's view, reached by the search, behind nearer surfaces; may it cast a shadow into what is seen; which reflections is it in; does it
// dissolve into the far terrain) and then which stretches of its faces each pass draws (FaceDirections.hpp), and writes the draw commands of the
// passes into the segment of its pass and pool page, where an indirect count draw takes them. Compute shaders, in three entry points:
// cellUpdateMain and drawableUpdateMain apply what changed in the two tables, and cullMain does the work.

static const uint MAX_PAGES = 64;
// The draw commands are in segments, one for each pool page of each pass: the main pass, the dissolving chunks (drawn after it), the shadow map
// and each reflection.
static const uint KEYS = 6 * MAX_PAGES;
static const uint KEY_MAIN = 0;
static const uint KEY_FADE = MAX_PAGES;
static const uint KEY_SHADOW = 2 * MAX_PAGES;
static const uint KEY_MIRROR = 3 * MAX_PAGES;

// Counters after the draw counts of the keys.
static const uint STAT_HIDDEN = KEYS + 0;          // chunks the search did not reach (counted on each chunk's primary entry)
static const uint STAT_OCCLUDED = KEYS + 1;        // behind nearer surfaces in the picture of a recent frame
static const uint STAT_SHADOW_OCCLUDED = KEYS + 2; // hidden from the sun
static const uint STAT_SEEN = KEYS + 3;            // chunks drawn in the main pass
static const uint STAT_SHADOW_CASTERS = KEYS + 4;  // meshes drawn into the shadow map
static const uint STAT_MAIN_MESHES = KEYS + 5;
static const uint STAT_MAIN_TRIANGLES = KEYS + 6;
static const uint STAT_SHADOW_TRIANGLES = KEYS + 7;
static const uint STAT_MIRROR_TRIANGLES = KEYS + 8;
static const uint STAT_MIRROR_MESHES = KEYS + 9;
static const uint STAT_COMMANDS = KEYS + 10;
static const uint COUNTER_WORDS = KEYS + 16;

// What a frame's culling is told (the flags of `counts.y`).
static const uint FLAG_CULLING = 1u << 0;           // the camera's frustum is used (else everything is in view)
static const uint FLAG_CAVES = 1u << 1;             // the search of the caves' culling was made
static const uint FLAG_OCCLUSION = 1u << 2;         // the picture of nearer surfaces is used
static const uint FLAG_SUN = 1u << 3;               // the sun's frustum is used
static const uint FLAG_HULL = 1u << 4;              // and the outline of what is seen
static const uint FLAG_SHADOW_OCCLUSION = 1u << 5;  // the sun's picture of nearer surfaces
static const uint FLAG_DIRECTIONS = 1u << 6;        // the faces that look away are left out
static const uint FLAG_EYE = 1u << 7;               // the eye is known (the main pass leaves out the faces that look away from it)
static const uint FLAG_FADE = 1u << 8;              // the chunks at the edge dissolve into the far terrain
static const uint FLAG_NO_SHADOW_PASS = 1u << 9;    // the shadow map is not drawn (the shadows are traced): no commands for it

// The cells' state (see GpuCellUpdate).
static const uint CELL_START = 0x1u;
static const uint CELL_ENTERED = 0x2u;
static const uint CELL_REACHED_SHIFT = 3u;
static const uint CELL_KNOWN = 1u << 11;
static const uint CELL_HOLDS = 1u << 12;

// What a table entry is (the flags of a drawable).
static const uint DRAWABLE_VALID = 1u << 0;
static const uint DRAWABLE_SHADOW_MESH = 1u << 1;   // the merged mesh for the shadow map: it is in no other pass
static const uint DRAWABLE_HAS_SHADOW_MESH = 1u << 2; // the chunk has one (the opaque meshes are not drawn into the shadow map then)
static const uint DRAWABLE_PART = 1u << 3;          // the faces that look into a region (bits 4 to 6: which)
static const uint DRAWABLE_PRIMARY = 1u << 7;       // the one the chunk's counts are made on

static const uint ALL_DIRECTIONS = 0x3Fu;
static const float DEPTH_MARGIN = 2.0;
static const float MIN_DISTANCE = 0.01;

struct Drawable
{
    float originX;
    float originY;
    float originZ;
    uint pad;
    uint boundsLow;   // x, y and z in blocks from the origin, a byte each
    uint boundsHigh;
    uint coordXY;     // the chunk's x (low 16 bits) and y (high 16 bits)
    uint flags;       // DRAWABLE_*, and in the high 16 bits the chunk's z
    uint firstIndex;
    int vertexOffset;
    uint indexCount;
    uint page;
    uint groups0;     // the six groups of faces, 16 bits each: 0 | 1 << 16
    uint groups1;
    uint groups2;
    float scale;
};

struct CullParams
{
    float4 planes[30];       // the camera's frustum (6), the sun's (6) and each reflection's (6 each)
    float4 hullEdges[32];    // (normal x, normal y, offset, 0)
    float4 sunColumns[4];    // the sun's view projection, a column each
    float4 occColumns[4];    // the picture's (of nearer surfaces) view projection
    float4 occEye;           // where the picture was taken from (w: known)
    float4 occInfo;          // width, height, depth margin
    float4 shadowColumns[4]; // the sun's picture's view projection
    float4 shadowInfo;       // width, height, depth per unit, the z of the depth's gradient
    float4 eye;              // the camera
    float4 fade;             // center x and y, where the dissolving starts, where it ends
    float4 mirrorEye[3];     // where the mirrored cameras are (w: the height of the plane)
    float4 mirrorArea;       // center x and y, radius
    uint4 counts;            // entries, flags, dimension of the grid, stamp of the search
    uint4 grid;              // mask of the grid, layers, run gap, directions of the shadow pass
    int4 margins;            // margin of the picture, margin of the sun's, edges of the outline, mirrors
    uint4 keyBase[(KEYS + 1 + 3) / 4]; // where each key's segment starts in the commands (the next key's start is its end)
};

struct UpdateParams
{
    uint count;
    uint first;
};
[[vk::push_constant]] ConstantBuffer<UpdateParams> updateParams;

[[vk::binding(0, 0)]] ConstantBuffer<CullParams> params;
[[vk::binding(1, 0)]] RWStructuredBuffer<Drawable> drawables;
[[vk::binding(2, 0)]] RWStructuredBuffer<uint4> cells;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> commands;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> counters;
[[vk::binding(5, 0)]] RWStructuredBuffer<float4> instances;
[[vk::binding(6, 0)]] StructuredBuffer<float> occDistances;
[[vk::binding(7, 0)]] StructuredBuffer<float> shadowDistances;
[[vk::binding(8, 0)]] StructuredBuffer<uint4> cellUpdates;      // (index, identity, stamp, state)
[[vk::binding(9, 0)]] StructuredBuffer<uint> drawableUpdates;   // (slot, 3 spare words, then the entry's 16 words), 20 words each

uint keyStart(uint key)
{
    return params.keyBase[key >> 2][key & 3u];
}

bool intersects(uint first, float3 low, float3 high)
{
    for (uint p = 0; p < 6; ++p)
    {
        float4 plane = params.planes[first + p];
        // The corner of the box furthest along the plane's normal: if even that is behind the plane, the whole box is.
        float3 corner = float3(plane.x >= 0.0 ? high.x : low.x, plane.y >= 0.0 ? high.y : low.y, plane.z >= 0.0 ? high.z : low.z);
        if (plane.x * corner.x + plane.y * corner.y + plane.z * corner.z + plane.w < 0.0)
        {
            return false;
        }
    }
    return true;
}

// Whether a box, seen from the sun (the map's clip space), touches the outline of what is seen (World's insideShadowHull).
bool insideHull(float3 low, float3 high)
{
    int count = params.margins.z;
    if (count == 0)
    {
        return true;
    }
    float3 middle = 0.5 * (low + high);
    float3 half = 0.5 * (high - low);
    float4 c0 = params.sunColumns[0];
    float4 c1 = params.sunColumns[1];
    float4 c2 = params.sunColumns[2];
    float4 c3 = params.sunColumns[3];
    float2 center = float2(c0.x * middle.x + c1.x * middle.y + c2.x * middle.z + c3.x,
                           c0.y * middle.x + c1.y * middle.y + c2.y * middle.z + c3.y);
    float2 reach = float2(abs(c0.x) * half.x + abs(c1.x) * half.y + abs(c2.x) * half.z,
                          abs(c0.y) * half.x + abs(c1.y) * half.y + abs(c2.y) * half.z);
    for (int i = 0; i < count; ++i)
    {
        float4 edge = params.hullEdges[i];
        if (edge.x * center.x + edge.y * center.y - (abs(edge.x) * reach.x + abs(edge.y) * reach.y) > edge.z)
        {
            return false;
        }
    }
    return true;
}

// OcclusionBuffer::isOccluded(): whether a box was hidden behind nearer surfaces in a picture (a camera's: view distances; the sun's: depths).
bool isOccluded(StructuredBuffer<float> distances, float4 c0, float4 c1, float4 c2, float4 c3, uint w, uint h, bool fromCamera, float3 pictureEye,
                bool eyeKnown, float gradientZ, float depthPerUnit, float3 boxMin, float3 boxMax, int margin)
{
    float3 size = boxMax - boxMin;
    float4 origin = c0 * boxMin.x + c1 * boxMin.y + c2 * boxMin.z + c3;
    float4 stepX = c0 * size.x;
    float4 stepY = c1 * size.y;
    float4 stepZ = c2 * size.z;

    float lowX = 3.0e38;
    float highX = -3.0e38;
    float lowY = 3.0e38;
    float highY = -3.0e38;
    float cornerX[8];
    float cornerY[8];
    float cornerValue[8];
    float nearest = 3.0e38;
    for (int corner = 0; corner < 8; ++corner)
    {
        float4 clip = origin;
        if ((corner & 1) != 0)
        {
            clip += stepX;
        }
        if ((corner & 2) != 0)
        {
            clip += stepY;
        }
        if ((corner & 4) != 0)
        {
            clip += stepZ;
        }
        float inverse = 1.0;
        float value = clip.z;
        if (fromCamera)
        {
            if (clip.w < MIN_DISTANCE)
            {
                return false;
            }
            inverse = 1.0 / clip.w;
            value = clip.w;
        }
        else if (clip.z < 0.0 || clip.z > 1.0)
        {
            return false;
        }
        float x = clip.x * inverse;
        float y = clip.y * inverse;
        cornerX[corner] = x;
        cornerY[corner] = y;
        cornerValue[corner] = value;
        lowX = min(lowX, x);
        highX = max(highX, x);
        lowY = min(lowY, y);
        highY = max(highY, y);
        nearest = min(nearest, value);
    }

    if (lowX < -1.0 || highX > 1.0 || lowY < -1.0 || highY > 1.0)
    {
        return false;
    }

    int iw = int(w);
    int ih = int(h);
    int firstX = clamp(int(floor((lowX * 0.5 + 0.5) * float(iw))) - margin, 0, iw - 1);
    int lastX = clamp(int(floor((highX * 0.5 + 0.5) * float(iw))) + margin, 0, iw - 1);
    float rowLow = fromCamera ? 0.5 - highY * 0.5 : lowY * 0.5 + 0.5;
    float rowHigh = fromCamera ? 0.5 - lowY * 0.5 : highY * 0.5 + 0.5;
    int firstY = clamp(int(floor(rowLow * float(ih))) - margin, 0, ih - 1);
    int lastY = clamp(int(floor(rowHigh * float(ih))) + margin, 0, ih - 1);

    float depthMargin = fromCamera ? DEPTH_MARGIN : DEPTH_MARGIN * depthPerUnit;
    {
        float limit = nearest - depthMargin;
        bool hidden = true;
        for (int y = firstY; y <= lastY && hidden; ++y)
        {
            for (int x = firstX; x <= lastX; ++x)
            {
                if (distances[y * iw + x] >= limit)
                {
                    hidden = false;
                    break;
                }
            }
        }
        if (hidden)
        {
            return true;
        }
    }

    bool fromAbove = fromCamera ? (eyeKnown && pictureEye.z > boxMax.z + 1.0) : gradientZ < -0.05 * depthPerUnit;
    if (!fromAbove)
    {
        return false;
    }
    float x0 = cornerX[4];
    float y0 = cornerY[4];
    float x1 = cornerX[5];
    float y1 = cornerY[5];
    float x2 = cornerX[6];
    float y2 = cornerY[6];
    float f0 = fromCamera ? 1.0 / cornerValue[4] : cornerValue[4];
    float f1 = fromCamera ? 1.0 / cornerValue[5] : cornerValue[5];
    float f2 = fromCamera ? 1.0 / cornerValue[6] : cornerValue[6];
    float det = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (abs(det) < 1e-9)
    {
        return false;
    }
    float fx = ((f1 - f0) * (y2 - y0) - (y1 - y0) * (f2 - f0)) / det;
    float fy = ((x1 - x0) * (f2 - f0) - (f1 - f0) * (x2 - x0)) / det;
    float slack = abs(fx) * (1.0 / float(iw)) + abs(fy) * (1.0 / float(ih));
    for (int y = firstY; y <= lastY; ++y)
    {
        float rowPosition = (float(y) + 0.5) * 2.0 / float(ih);
        float partY = fromCamera ? 1.0 - rowPosition : rowPosition - 1.0;
        for (int x = firstX; x <= lastX; ++x)
        {
            float partX = (float(x) + 0.5) * 2.0 / float(iw) - 1.0;
            float f = f0 + fx * (partX - x0) + fy * (partY - y0);
            float value = distances[y * iw + x];
            if (fromCamera)
            {
                float nearestF = f + slack;
                if (nearestF <= 0.0 || (value + DEPTH_MARGIN) * nearestF >= 1.0)
                {
                    return false;
                }
            }
            else if (value + depthMargin >= f - slack)
            {
                return false;
            }
        }
    }
    return true;
}

uint directionsFacing(float3 eye, float3 low, float3 high)
{
    uint mask = 0;
    mask |= (eye.x > low.x ? 1u : 0u) << 0;  // +X
    mask |= (eye.x < high.x ? 1u : 0u) << 5; // -X
    mask |= (eye.y > low.y ? 1u : 0u) << 1;  // +Y
    mask |= (eye.y < high.y ? 1u : 0u) << 4; // -Y
    mask |= (eye.z > low.z ? 1u : 0u) << 2;  // +Z
    mask |= (eye.z < high.z ? 1u : 0u) << 3; // -Z
    return mask;
}

void unpackGroups(Drawable d, out uint g[6])
{
    g[0] = d.groups0 & 0xFFFFu;
    g[1] = d.groups0 >> 16;
    g[2] = d.groups1 & 0xFFFFu;
    g[3] = d.groups1 >> 16;
    g[4] = d.groups2 & 0xFFFFu;
    g[5] = d.groups2 >> 16;
}

uint groupIndices(uint g[6], uint directions)
{
    uint total = 0;
    for (uint direction = 0; direction < 6; ++direction)
    {
        if (((directions >> direction) & 1u) != 0)
        {
            total += g[direction];
        }
    }
    return total;
}

uint joinSmallGaps(uint directions, uint g[6], uint maxGap)
{
    uint result = directions;
    int previous = -1;
    uint gap = 0;
    for (int direction = 0; direction < 6; ++direction)
    {
        if (((directions >> uint(direction)) & 1u) != 0)
        {
            if (previous >= 0 && gap > 0 && gap < maxGap)
            {
                for (int between = previous + 1; between < direction; ++between)
                {
                    result |= 1u << uint(between);
                }
            }
            previous = direction;
            gap = 0;
        }
        else
        {
            gap += g[direction];
        }
    }
    return result;
}

// Writes the commands for a mesh's faces of the given directions into the segment of the key; returns how many triangles they draw.
uint emitRuns(uint key, Drawable d, uint g[6], bool grouped, uint directions, uint instance)
{
    uint firstRun[3] = {0, 0, 0};
    uint countRun[3] = {0, 0, 0};
    uint runs = 0;
    if (!grouped)
    {
        // Not grouped: the whole mesh.
        if (d.indexCount > 0)
        {
            firstRun[0] = 0;
            countRun[0] = d.indexCount;
            runs = 1;
        }
    }
    else
    {
        uint offset = 0;
        for (uint direction = 0; direction < 6; ++direction)
        {
            uint size = g[direction];
            if (size > 0 && ((directions >> direction) & 1u) != 0)
            {
                if (runs > 0 && firstRun[runs - 1] + countRun[runs - 1] == offset)
                {
                    countRun[runs - 1] += size;
                }
                else
                {
                    firstRun[runs] = offset;
                    countRun[runs] = size;
                    ++runs;
                }
            }
            offset += size;
        }
    }
    uint indices = 0;
    uint start = keyStart(key);
    uint capacity = keyStart(key + 1) - start;
    for (uint r = 0; r < runs; ++r)
    {
        uint slot;
        InterlockedAdd(counters[key], 1, slot);
        indices += countRun[r];
        if (slot < capacity)
        {
            uint at = (start + slot) * 5;
            commands[at + 0] = countRun[r];
            commands[at + 1] = 1;
            commands[at + 2] = d.firstIndex + firstRun[r];
            commands[at + 3] = uint(d.vertexOffset);
            commands[at + 4] = instance;
        }
    }
    return indices;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void cellUpdateMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= updateParams.count)
    {
        return;
    }
    uint4 update = cellUpdates[id.x];
    // (index, identity, stamp, state) -> the cell: identity, stamp, state.
    cells[update.x] = uint4(update.y, update.z, update.w, 0);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void drawableUpdateMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= updateParams.count)
    {
        return;
    }
    uint at = id.x * 20;
    uint slot = drawableUpdates[at];
    Drawable d;
    d.originX = asfloat(drawableUpdates[at + 4]);
    d.originY = asfloat(drawableUpdates[at + 5]);
    d.originZ = asfloat(drawableUpdates[at + 6]);
    d.pad = 0;
    d.boundsLow = drawableUpdates[at + 8];
    d.boundsHigh = drawableUpdates[at + 9];
    d.coordXY = drawableUpdates[at + 10];
    d.flags = drawableUpdates[at + 11];
    d.firstIndex = drawableUpdates[at + 12];
    d.vertexOffset = int(drawableUpdates[at + 13]);
    d.indexCount = drawableUpdates[at + 14];
    d.page = drawableUpdates[at + 15];
    d.groups0 = drawableUpdates[at + 16];
    d.groups1 = drawableUpdates[at + 17];
    d.groups2 = drawableUpdates[at + 18];
    d.scale = asfloat(drawableUpdates[at + 19]);
    drawables[slot] = d;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void cullMain(uint3 id : SV_DispatchThreadID)
{
    uint index = id.x;
    if (index >= params.counts.x)
    {
        return;
    }
    Drawable d = drawables[index];
    if ((d.flags & DRAWABLE_VALID) == 0)
    {
        return;
    }
    uint flags = params.counts.y;
    bool primary = (d.flags & DRAWABLE_PRIMARY) != 0;
    bool shadowMesh = (d.flags & DRAWABLE_SHADOW_MESH) != 0;
    bool hasShadowMesh = (d.flags & DRAWABLE_HAS_SHADOW_MESH) != 0;

    float3 origin = float3(d.originX, d.originY, d.originZ);
    float3 boxMin = origin + float3(float(d.boundsLow & 0xFFu), float((d.boundsLow >> 8) & 0xFFu), float((d.boundsLow >> 16) & 0xFFu));
    float3 boxMax = origin + float3(float(d.boundsHigh & 0xFFu), float((d.boundsHigh >> 8) & 0xFFu), float((d.boundsHigh >> 16) & 0xFFu));

    // In the camera's view, and reached by the search of the caves' culling (only a chunk in view is searched, and only one that it knows
    // was left out is not drawn).
    bool seen = (flags & FLAG_CULLING) == 0 || intersects(0, boxMin, boxMax);
    int x = int(d.coordXY << 16) >> 16;
    int y = int(d.coordXY) >> 16;
    int z = int(d.flags) >> 16;
    bool searched = seen && (flags & FLAG_CAVES) != 0 && z >= 0 && z < int(params.grid.y);
    bool reachable = true;
    uint reached = 0xFFu;
    if (searched)
    {
        uint dimension = params.counts.z;
        uint cellIndex = (uint(x) & params.grid.x) + (uint(y) & params.grid.x) * dimension + uint(z) * dimension * dimension;
        uint4 cell = cells[cellIndex];
        bool holds = (cell.z & CELL_HOLDS) != 0 && cell.x == d.coordXY;
        if (holds)
        {
            reachable = cell.y == params.counts.w && (cell.z & (CELL_START | CELL_ENTERED)) != 0;
            if (reachable && (cell.z & CELL_KNOWN) != 0)
            {
                reached = (cell.z >> CELL_REACHED_SHIFT) & 0xFFu;
            }
        }
    }
    if (searched && !reachable)
    {
        seen = false;
        if (primary)
        {
            InterlockedAdd(counters[STAT_HIDDEN], 1);
        }
    }
    if (seen && (flags & FLAG_OCCLUSION) != 0 &&
        isOccluded(occDistances, params.occColumns[0], params.occColumns[1], params.occColumns[2], params.occColumns[3], uint(params.occInfo.x),
                   uint(params.occInfo.y), true, params.occEye.xyz, params.occEye.w > 0.5, 0.0, 0.0, boxMin, boxMax, params.margins.x))
    {
        seen = false;
        if (primary)
        {
            InterlockedAdd(counters[STAT_OCCLUDED], 1);
        }
    }
    bool casts = (flags & FLAG_SUN) != 0 && (flags & FLAG_NO_SHADOW_PASS) == 0 && intersects(6, boxMin, boxMax);
    if (casts && (flags & FLAG_HULL) != 0 && !insideHull(boxMin, boxMax))
    {
        casts = false;
    }
    if (casts && (flags & FLAG_SHADOW_OCCLUSION) != 0 &&
        isOccluded(shadowDistances, params.shadowColumns[0], params.shadowColumns[1], params.shadowColumns[2], params.shadowColumns[3],
                   uint(params.shadowInfo.x), uint(params.shadowInfo.y), false, float3(0.0), false, params.shadowInfo.w, params.shadowInfo.z, boxMin,
                   boxMax, params.margins.y))
    {
        casts = false;
        if (primary)
        {
            InterlockedAdd(counters[STAT_SHADOW_OCCLUDED], 1);
        }
    }
    // The reflections see the chunks above their plane, near the point details are wanted around, and in their view.
    uint mirrored = 0;
    int mirrorCount = params.margins.w;
    if (mirrorCount > 0)
    {
        float3 middle = 0.5 * (boxMin + boxMax);
        float3 half = 0.5 * (boxMax - boxMin);
        if (abs(middle.x - params.mirrorArea.x) <= params.mirrorArea.z + half.x && abs(middle.y - params.mirrorArea.y) <= params.mirrorArea.z + half.y)
        {
            for (int i = 0; i < mirrorCount; ++i)
            {
                if (boxMax.z > params.mirrorEye[i].w && intersects(12 + 6 * uint(i), boxMin, boxMax))
                {
                    mirrored |= 1u << uint(i);
                }
            }
        }
    }
    if (searched && !reachable)
    {
        mirrored = 0;
    }
    if (!seen && !casts && mirrored == 0)
    {
        return;
    }

    // At the edge of the loaded world the chunks dissolve into the far terrain.
    bool fading = false;
    bool gone = false;
    if (seen && (flags & FLAG_FADE) != 0)
    {
        float2 low = boxMin.xy;
        float2 high = boxMax.xy;
        float2 center = params.fade.xy;
        float2 nearestPoint = clamp(center, low, high);
        if (distance(center, nearestPoint) >= params.fade.w)
        {
            gone = true;
        }
        else
        {
            float2 farthest = float2(abs(center.x - low.x) > abs(center.x - high.x) ? low.x : high.x,
                                     abs(center.y - low.y) > abs(center.y - high.y) ? low.y : high.y);
            fading = distance(center, farthest) > params.fade.z;
        }
    }
    bool drawnByCamera = seen && !gone;
    if (primary && drawnByCamera)
    {
        InterlockedAdd(counters[STAT_SEEN], 1);
    }

    uint g[6];
    unpackGroups(d, g);
    uint runGap = params.grid.z;
    bool grouped = (flags & FLAG_DIRECTIONS) != 0 && groupIndices(g, ALL_DIRECTIONS) == d.indexCount;
    uint instance = index;
    uint page = d.page;
    bool wroteInstance = false;

    if (shadowMesh)
    {
        // The sun's shadow map draws the merged faces of the chunk, whole chunks of them at once.
        if (casts)
        {
            uint directions = ALL_DIRECTIONS;
            bool draw = true;
            if (grouped)
            {
                directions = joinSmallGaps(params.grid.w, g, runGap);
                draw = groupIndices(g, directions) > 0;
            }
            if (draw)
            {
                uint triangles = emitRuns(KEY_SHADOW + page, d, g, grouped, directions, instance) / 3;
                InterlockedAdd(counters[STAT_SHADOW_TRIANGLES], triangles);
                InterlockedAdd(counters[STAT_SHADOW_CASTERS], 1);
                wroteInstance = true;
            }
        }
    }
    else
    {
        bool isPart = (d.flags & DRAWABLE_PART) != 0;
        uint part = (d.flags >> 4) & 7u;
        // The parts that look into a region are drawn only if the search reached the region.
        bool partSeen = !isPart || ((reached >> part) & 1u) != 0;
        bool drawMain = drawnByCamera && partSeen;
        bool drawShadow = casts && !hasShadowMesh;
        uint drawMirrors = partSeen ? mirrored : 0;
        uint mainDirections = ALL_DIRECTIONS;
        uint shadowDirections = ALL_DIRECTIONS;
        uint mirrorDirections[3] = {ALL_DIRECTIONS, ALL_DIRECTIONS, ALL_DIRECTIONS};
        if (grouped)
        {
            if (drawMain && (flags & FLAG_EYE) != 0)
            {
                mainDirections = joinSmallGaps(directionsFacing(params.eye.xyz, boxMin, boxMax), g, runGap);
                drawMain = groupIndices(g, mainDirections) > 0;
            }
            if (drawShadow)
            {
                shadowDirections = joinSmallGaps(params.grid.w, g, runGap);
                drawShadow = groupIndices(g, shadowDirections) > 0;
            }
            for (int i = 0; i < mirrorCount; ++i)
            {
                if ((drawMirrors & (1u << uint(i))) != 0)
                {
                    uint directions = joinSmallGaps(directionsFacing(params.mirrorEye[i].xyz, boxMin, boxMax), g, runGap);
                    mirrorDirections[i] = directions;
                    if (groupIndices(g, directions) == 0)
                    {
                        drawMirrors &= ~(1u << uint(i));
                    }
                }
            }
        }
        if (drawMain)
        {
            uint triangles = emitRuns((fading ? KEY_FADE : KEY_MAIN) + page, d, g, grouped, mainDirections, instance) / 3;
            InterlockedAdd(counters[STAT_MAIN_TRIANGLES], triangles);
            InterlockedAdd(counters[STAT_MAIN_MESHES], 1);
            wroteInstance = true;
        }
        if (drawShadow)
        {
            uint triangles = emitRuns(KEY_SHADOW + page, d, g, grouped, shadowDirections, instance) / 3;
            InterlockedAdd(counters[STAT_SHADOW_TRIANGLES], triangles);
            InterlockedAdd(counters[STAT_SHADOW_CASTERS], 1);
            wroteInstance = true;
        }
        for (int i = 0; i < mirrorCount; ++i)
        {
            if ((drawMirrors & (1u << uint(i))) != 0)
            {
                uint triangles = emitRuns(KEY_MIRROR + uint(i) * MAX_PAGES + page, d, g, grouped, mirrorDirections[i], instance) / 3;
                InterlockedAdd(counters[STAT_MIRROR_TRIANGLES], triangles);
                InterlockedAdd(counters[STAT_MIRROR_MESHES], 1);
                wroteInstance = true;
            }
        }
    }

    if (wroteInstance)
    {
        // The mesh's vertices hold positions in its own units; the columns scaled by the mesh's scale turn them into blocks.
        instances[index * 4 + 0] = float4(d.scale, 0.0, 0.0, 0.0);
        instances[index * 4 + 1] = float4(0.0, d.scale, 0.0, 0.0);
        instances[index * 4 + 2] = float4(0.0, 0.0, d.scale, 0.0);
        instances[index * 4 + 3] = float4(origin, 1.0);
    }
}
