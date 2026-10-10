// How much of the geometry the main pass is given is really seen, with no window and no GPU: it generates the terrain around a point and meshes it, takes
// the chunks the game would draw from a camera (the frustum, the caves' search, the faces that look toward the eye), draws their triangles into a
// depth picture with a small software rasterizer (2560x1331 pixels, 2x4 samples each, like the game's 8x multisampling), and counts the triangles by
// what became of them: seen (they won at least one sample), hidden (they covered samples, all taken by nearer surfaces), covering none, facing
// away, or out of the picture. It says how much a finer culling could take out of what the game draws now.
//
//   visibility_check [radiusInChunks=40] [centerX=200] [centerY=511]
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <thread>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "Blocks.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/ChunkMesher.hpp"
#include "Engine/ChunkVisibility.hpp"
#include "Engine/FaceDirections.hpp"
#include "Engine/Frustum.hpp"
#include "Engine/OcclusionBuffer.hpp"
#include "WorldGenerator.hpp"

namespace {

constexpr int LAYERS = 8;
constexpr int WIDTH = 2560;
constexpr int HEIGHT = 1331;
constexpr int SAMPLES_X = 2;
constexpr int SAMPLES_Y = 4;
constexpr int GRID_W = WIDTH * SAMPLES_X;
constexpr int GRID_H = HEIGHT * SAMPLES_Y;

struct ChunkKeyHash {
  std::size_t operator()(glm::ivec3 const &c) const {
    return static_cast<std::size_t>(c.x) * 73856093u ^ static_cast<std::size_t>(c.y) * 19349663u ^ static_cast<std::size_t>(c.z) * 83492791u;
  }
};

double wallSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

unsigned threadCount() {
  return std::max(2u, std::thread::hardware_concurrency() / 2);
}

template <typename Work> void parallelFor(std::size_t count, Work work) {
  std::atomic<std::size_t> next{0};
  std::vector<std::thread> pool;
  for (unsigned t = 0; t < threadCount(); ++t) {
    pool.emplace_back([&] {
      for (std::size_t i = next.fetch_add(1); i < count; i = next.fetch_add(1)) {
        work(i);
      }
    });
  }
  for (std::thread &thread : pool) {
    thread.join();
  }
}

// One part of a chunk's opaque faces as the game draws it.
struct Piece {
  MeshData mesh;
  FaceGroups groups{};
  int region = -1; // the region it looks into (-1: the faces that look out of the chunk)
};

struct MeshedChunk {
  glm::ivec3 coord;
  ChunkBounds bounds;
  std::vector<Piece> pieces;
};

// A triangle in the picture's samples: where its corners are (x, y in samples), their depths, and the chunk it belongs to.
struct ScreenTriangle {
  float x[3];
  float y[3];
  float z[3];
  uint32_t chunk;
  uint32_t cluster;
};

// A stretch of a chunk's triangles that a finer culling would take or leave as one: its box and how many triangles the game submits for it.
struct Cluster {
  glm::vec3 low{1e30f};
  glm::vec3 high{-1e30f};
  uint32_t triangles = 0;
  uint32_t chunk = 0;
};

constexpr uint32_t CLUSTER_QUADS = 64;
constexpr int PART_COLUMNS = 256;
constexpr int PART_ROWS = 144;

// Calls fragment(index of the sample, depth) for each sample of the rows [rowBegin, rowEnd) that the triangle covers.
template <typename Fragment> void rasterize(ScreenTriangle const &t, int rowBegin, int rowEnd, Fragment &&fragment) {
  float const minX = std::min({t.x[0], t.x[1], t.x[2]});
  float const maxX = std::max({t.x[0], t.x[1], t.x[2]});
  float const minY = std::min({t.y[0], t.y[1], t.y[2]});
  float const maxY = std::max({t.y[0], t.y[1], t.y[2]});
  int const x0 = std::max(0, static_cast<int>(std::floor(minX - 0.5f)));
  int const x1 = std::min(GRID_W - 1, static_cast<int>(std::ceil(maxX - 0.5f)));
  int const y0 = std::max(rowBegin, static_cast<int>(std::floor(minY - 0.5f)));
  int const y1 = std::min(rowEnd - 1, static_cast<int>(std::ceil(maxY - 0.5f)));
  if (x0 > x1 || y0 > y1) {
    return;
  }
  float const area = (t.x[1] - t.x[0]) * (t.y[2] - t.y[0]) - (t.y[1] - t.y[0]) * (t.x[2] - t.x[0]);
  if (area == 0.0f) {
    return;
  }
  float const inverse = 1.0f / area;
  for (int y = y0; y <= y1; ++y) {
    float const py = static_cast<float>(y) + 0.5f;
    for (int x = x0; x <= x1; ++x) {
      float const px = static_cast<float>(x) + 0.5f;
      float const w0 = ((t.x[1] - px) * (t.y[2] - py) - (t.y[1] - py) * (t.x[2] - px)) * inverse;
      float const w1 = ((t.x[2] - px) * (t.y[0] - py) - (t.y[2] - py) * (t.x[0] - px)) * inverse;
      float const w2 = 1.0f - w0 - w1;
      if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) {
        continue;
      }
      fragment(static_cast<std::size_t>(y) * GRID_W + static_cast<std::size_t>(x), w0 * t.z[0] + w1 * t.z[1] + w2 * t.z[2]);
    }
  }
}

} // namespace

int main(int argc, char **argv) {
  int const radius = argc > 1 ? std::atoi(argv[1]) : 40;
  glm::vec2 const center(argc > 2 ? static_cast<float>(std::atof(argv[2])) : 200.0f, argc > 3 ? static_cast<float>(std::atof(argv[3])) : 511.0f);
  glm::ivec2 const centerColumn(static_cast<int>(std::floor(center.x / CHUNK_SIZE)), static_cast<int>(std::floor(center.y / CHUNK_SIZE)));

  WorldGenerator const generator(1337, LAYERS * CHUNK_SIZE);
  std::vector<BlockType> const blockTypes = makeBlockTypes();

  std::vector<glm::ivec2> columns;
  for (int y = -radius - 1; y <= radius + 1; ++y) {
    for (int x = -radius - 1; x <= radius + 1; ++x) {
      columns.push_back(centerColumn + glm::ivec2(x, y));
    }
  }
  double wall = wallSeconds();
  std::vector<std::vector<std::optional<Chunk>>> generated(columns.size());
  parallelFor(columns.size(), [&](std::size_t i) { generated[i] = generator.generateColumn(columns[i], LAYERS); });
  std::unordered_map<glm::ivec3, Chunk const *, ChunkKeyHash> chunks;
  for (std::size_t i = 0; i < columns.size(); ++i) {
    for (std::size_t z = 0; z < generated[i].size(); ++z) {
      if (generated[i][z]) {
        chunks[{columns[i].x, columns[i].y, static_cast<int>(z)}] = &*generated[i][z];
      }
    }
  }
  std::printf("generation: %zu chunks, %.1f s\n", chunks.size(), wallSeconds() - wall);

  std::vector<std::pair<glm::ivec3, Chunk const *>> list(chunks.begin(), chunks.end());
  std::vector<ChunkRegions> regions(list.size(), ChunkRegions::unknown());
  std::vector<uint8_t> meshed(list.size(), 0);
  std::vector<MeshedChunk> meshes(list.size());
  wall = wallSeconds();
  parallelFor(list.size(), [&](std::size_t i) {
    glm::ivec3 const coord = list[i].first;
    if (std::abs(coord.x - centerColumn.x) > radius || std::abs(coord.y - centerColumn.y) > radius) {
      return;
    }
    ChunkNeighbours neighbours{};
    for (int dz = -1; dz <= 1; ++dz) {
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          if (dx != 0 || dy != 0 || dz != 0) {
            auto it = chunks.find(coord + glm::ivec3(dx, dy, dz));
            neighbours[chunkNeighbourIndex({dx, dy, dz})] = it != chunks.end() ? it->second : nullptr;
          }
        }
      }
    }
    ChunkMeshes result = meshChunk(*list[i].second, blockTypes, neighbours, nullptr, glm::ivec2(coord.x, coord.y) * CHUNK_SIZE);
    regions[i] = result.regions;
    MeshedChunk &out = meshes[i];
    out.coord = coord;
    out.bounds = result.bounds;
    if (!result.opaque.indices.empty()) {
      out.pieces.push_back(Piece{std::move(result.opaque), result.opaqueGroups, -1});
    }
    for (std::size_t region = 0; region < result.regionParts.size(); ++region) {
      if (!result.regionParts[region].mesh.indices.empty()) {
        out.pieces.push_back(Piece{std::move(result.regionParts[region].mesh), result.regionParts[region].groups, static_cast<int>(region)});
      }
    }
    meshed[i] = 1;
  });
  std::printf("meshing: %.1f s\n", wallSeconds() - wall);

  ChunkVisibility visibility;
  visibility.configure(radius + 1, LAYERS);
  for (std::size_t i = 0; i < list.size(); ++i) {
    if (meshed[i]) {
      visibility.setChunk(list[i].first, regions[i]);
    }
  }
  for (glm::ivec2 const &column : columns) {
    if (std::abs(column.x - centerColumn.x) > radius || std::abs(column.y - centerColumn.y) > radius) {
      continue;
    }
    for (int z = 0; z <= LAYERS; ++z) {
      glm::ivec3 const coord{column.x, column.y, z};
      if (z == LAYERS || !chunks.contains(coord)) {
        visibility.setOpen(coord);
      }
    }
  }

  struct Camera {
    char const *name;
    glm::vec3 eye;
    glm::vec3 target;
  };
  Camera const cameras[] = {
      {"overhead 800", {center.x, center.y - 60.0f, 800.0f}, {center.x, center.y + 400.0f, 27.0f}},
      {"overhead 300", {center.x, center.y - 60.0f, 300.0f}, {center.x, center.y + 400.0f, 27.0f}},
      {"middle 220", {center.x, center.y - 250.0f, 220.0f}, {center.x, center.y + 200.0f, 27.0f}},
      {"low 45", {center.x, center.y - 120.0f, 45.0f}, {center.x, center.y + 300.0f, 30.0f}},
      {"low 45 turned", {center.x + 60.0f, center.y, 45.0f}, {center.x - 300.0f, center.y - 100.0f, 30.0f}},
  };

  std::vector<float> depth(static_cast<std::size_t>(GRID_W) * GRID_H);
  for (Camera const &camera : cameras) {
    glm::mat4 const view = glm::lookAt(camera.eye, camera.target, glm::vec3(0.0f, 0.0f, 1.0f));
    glm::mat4 projection = glm::perspective(glm::radians(45.0f), static_cast<float>(WIDTH) / HEIGHT, 0.5f, 5000.0f);
    projection[1][1] *= -1.0f;
    glm::mat4 const viewProjection = projection * view;
    Frustum const frustum(viewProjection);
    glm::ivec3 const eyeChunk = glm::ivec3(glm::floor(camera.eye / static_cast<float>(CHUNK_SIZE)));
    if (!visibility.search(eyeChunk, frustum)) {
      std::printf("%-15s skipped: the camera is outside the generated area\n", camera.name);
      continue;
    }

    // The triangles the game would hand to the pipeline.
    std::vector<ScreenTriangle> triangles;
    std::vector<Cluster> clusters;
    uint64_t submitted = 0;
    uint64_t facingAway = 0;
    uint64_t outside = 0;
    uint64_t nearClipped = 0;
    uint64_t drawnChunks = 0;
    for (std::size_t i = 0; i < list.size(); ++i) {
      if (!meshed[i] || meshes[i].pieces.empty()) {
        continue;
      }
      MeshedChunk const &chunk = meshes[i];
      glm::vec3 const origin = glm::vec3(chunk.coord * CHUNK_SIZE);
      glm::vec3 const boxMin = origin + glm::vec3(chunk.bounds.min[0], chunk.bounds.min[1], chunk.bounds.min[2]);
      glm::vec3 const boxMax = origin + glm::vec3(chunk.bounds.max[0], chunk.bounds.max[1], chunk.bounds.max[2]);
      if (!frustum.intersectsBox(boxMin, boxMax)) {
        continue;
      }
      bool const searched = chunk.coord.z >= 0 && chunk.coord.z < LAYERS;
      if (searched && !visibility.isVisible(chunk.coord)) {
        continue;
      }
      uint8_t const reached = searched ? visibility.reachedRegions(chunk.coord) : 0xFF;
      uint8_t const wanted = directionsFacing(camera.eye, boxMin, boxMax);
      bool any = false;
      for (Piece const &piece : chunk.pieces) {
        if (piece.region >= 0 && !((reached >> piece.region) & 1u)) {
          continue;
        }
        uint8_t const directions = joinSmallGaps(wanted, piece.groups, 256);
        std::array<IndexRun, MAX_INDEX_RUNS> runs;
        int const runCount = faceRuns(piece.groups, static_cast<uint32_t>(piece.mesh.indices.size()), directions, runs);
        float const scale = 1.0f / piece.mesh.positionUnit;
        for (int r = 0; r < runCount; ++r) {
          uint32_t inCluster = CLUSTER_QUADS * 2; // (so that the first triangle of a run starts a cluster)
          for (uint32_t k = runs[static_cast<std::size_t>(r)].first; k + 2 < runs[static_cast<std::size_t>(r)].first + runs[static_cast<std::size_t>(r)].count; k += 3) {
            ++submitted;
            any = true;
            if (inCluster >= CLUSTER_QUADS * 2) {
              clusters.emplace_back();
              clusters.back().chunk = static_cast<uint32_t>(i);
              inCluster = 0;
            }
            ++inCluster;
            Cluster &cluster = clusters.back();
            ++cluster.triangles;
            glm::vec3 world[3];
            glm::vec4 clip[3];
            for (int c = 0; c < 3; ++c) {
              Vertex const &v = piece.mesh.vertices[piece.mesh.indices[k + static_cast<uint32_t>(c)]];
              world[c] = origin + glm::vec3(v.position[0], v.position[1], v.position[2]) * scale;
              clip[c] = viewProjection * glm::vec4(world[c], 1.0f);
              cluster.low = glm::min(cluster.low, world[c]);
              cluster.high = glm::max(cluster.high, world[c]);
            }
            glm::vec3 const normal = glm::cross(world[1] - world[0], world[2] - world[0]);
            if (glm::dot(normal, camera.eye - world[0]) <= 0.0f) {
              ++facingAway;
              continue;
            }
            if (clip[0].w <= 1e-3f || clip[1].w <= 1e-3f || clip[2].w <= 1e-3f) {
              ++nearClipped; // (counted apart: clipping it is not worked out here)
              continue;
            }
            auto outsideOf = [&](auto test) { return test(clip[0]) && test(clip[1]) && test(clip[2]); };
            if (outsideOf([](glm::vec4 const &p) { return p.x < -p.w; }) || outsideOf([](glm::vec4 const &p) { return p.x > p.w; }) ||
                outsideOf([](glm::vec4 const &p) { return p.y < -p.w; }) || outsideOf([](glm::vec4 const &p) { return p.y > p.w; }) ||
                outsideOf([](glm::vec4 const &p) { return p.z > p.w; })) {
              ++outside;
              continue;
            }
            ScreenTriangle t;
            for (int c = 0; c < 3; ++c) {
              float const inverseW = 1.0f / clip[c].w;
              t.x[c] = (clip[c].x * inverseW * 0.5f + 0.5f) * GRID_W;
              t.y[c] = (clip[c].y * inverseW * 0.5f + 0.5f) * GRID_H;
              t.z[c] = clip[c].z * inverseW;
            }
            t.chunk = static_cast<uint32_t>(i);
            t.cluster = static_cast<uint32_t>(clusters.size() - 1);
            triangles.push_back(t);
          }
        }
      }
      drawnChunks += any;
    }

    // The nearest depth in each sample, then which triangles won one.
    std::fill(depth.begin(), depth.end(), 2.0f);
    unsigned const bands = threadCount();
    auto bandRows = [&](unsigned band) { return std::pair<int, int>{static_cast<int>(static_cast<uint64_t>(GRID_H) * band / bands), static_cast<int>(static_cast<uint64_t>(GRID_H) * (band + 1) / bands)}; };
    parallelFor(bands, [&](std::size_t band) {
      auto [rowBegin, rowEnd] = bandRows(static_cast<unsigned>(band));
      for (ScreenTriangle const &t : triangles) {
        rasterize(t, rowBegin, rowEnd, [&](std::size_t sample, float z) {
          if (z < depth[sample]) {
            depth[sample] = z;
          }
        });
      }
    });
    std::vector<std::atomic<uint8_t>> state(triangles.size()); // 1: covers a sample; 2: wins one
    for (auto &s : state) {
      s.store(0, std::memory_order_relaxed);
    }
    parallelFor(bands, [&](std::size_t band) {
      auto [rowBegin, rowEnd] = bandRows(static_cast<unsigned>(band));
      for (std::size_t n = 0; n < triangles.size(); ++n) {
        uint8_t bits = 0;
        rasterize(triangles[n], rowBegin, rowEnd, [&](std::size_t sample, float z) {
          bits |= 1;
          if (z <= depth[sample]) {
            bits |= 2;
          }
        });
        if (bits) {
          state[n].fetch_or(bits, std::memory_order_relaxed);
        }
      }
    });
    uint64_t seen = 0;
    uint64_t hidden = 0;
    uint64_t covering = 0;
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> perChunk; // chunk -> (triangles, seen)
    for (std::size_t n = 0; n < triangles.size(); ++n) {
      uint8_t const bits = state[n].load(std::memory_order_relaxed);
      auto &entry = perChunk[triangles[n].chunk];
      ++entry.first;
      if (bits & 2) {
        ++seen;
        ++entry.second;
      } else if (bits & 1) {
        ++hidden;
      } else {
        ++covering;
      }
    }
    uint64_t chunksWithoutSeen = 0;
    uint64_t trianglesInThem = 0;
    uint64_t chunksFewSeen = 0;
    uint64_t trianglesInFew = 0;
    for (auto const &[chunk, entry] : perChunk) {
      if (entry.second == 0) {
        ++chunksWithoutSeen;
        trianglesInThem += entry.first;
      } else if (entry.second * 20 < entry.first) {
        ++chunksFewSeen;
        trianglesInFew += entry.first;
      }
    }
    // What the game's coarse picture of the depth (parts of the screen holding the farthest distance drawn there) could say, from this very frame's depth:
    // for whole chunks, and for the clusters.
    std::vector<float> parts(static_cast<std::size_t>(PART_COLUMNS) * PART_ROWS, 0.0f);
    {
      float const planeA = projection[2][2];
      float const planeB = projection[3][2];
      for (int gy = 0; gy < GRID_H; ++gy) {
        int const row = std::clamp((GRID_H - 1 - gy) * PART_ROWS / GRID_H, 0, PART_ROWS - 1);
        for (int gx = 0; gx < GRID_W; ++gx) {
          float const z = depth[static_cast<std::size_t>(gy) * GRID_W + static_cast<std::size_t>(gx)];
          float const distance = z >= 2.0f ? 1e9f : planeB / (z + planeA);
          float &part = parts[static_cast<std::size_t>(row) * PART_COLUMNS + static_cast<std::size_t>(gx * PART_COLUMNS / GRID_W)];
          part = std::max(part, distance);
        }
      }
    }
    OcclusionBuffer coarse(OcclusionBuffer::Kind::Camera, PART_COLUMNS, PART_ROWS);
    coarse.set(viewProjection, parts);
    std::unordered_map<uint32_t, bool> chunkCulled;
    uint64_t culledByChunks = 0;
    for (auto const &[chunk, entry] : perChunk) {
      glm::vec3 const origin = glm::vec3(meshes[chunk].coord * CHUNK_SIZE);
      ChunkBounds const &b = meshes[chunk].bounds;
      bool const culled = coarse.isOccluded(origin + glm::vec3(b.min[0], b.min[1], b.min[2]), origin + glm::vec3(b.max[0], b.max[1], b.max[2]), 1);
      chunkCulled[chunk] = culled;
      if (culled) {
        culledByChunks += entry.first;
      }
    }
    std::vector<uint8_t> clusterCulled(clusters.size(), 0);
    uint64_t culledByClusters = 0;
    for (std::size_t c = 0; c < clusters.size(); ++c) {
      if (coarse.isOccluded(clusters[c].low, clusters[c].high, 1)) {
        clusterCulled[c] = 1;
        culledByClusters += clusters[c].triangles;
      }
    }
    uint64_t seenInCulledChunks = 0;
    uint64_t seenInCulledClusters = 0;
    for (std::size_t n = 0; n < triangles.size(); ++n) {
      if (state[n].load(std::memory_order_relaxed) & 2) {
        seenInCulledChunks += chunkCulled[triangles[n].chunk];
        seenInCulledClusters += clusterCulled[triangles[n].cluster];
      }
    }
    auto percent = [&](uint64_t part) { return submitted > 0 ? 100.0 * static_cast<double>(part) / static_cast<double>(submitted) : 0.0; };
    std::printf("%-15s %zu chunks, %llu triangles submitted: seen %.1f%%, hidden %.1f%%, cover no sample %.1f%%, facing away %.1f%%, off the picture %.1f%%, "
                "near clipped %.1f%%\n",
                camera.name, static_cast<std::size_t>(drawnChunks), static_cast<unsigned long long>(submitted), percent(seen), percent(hidden),
                percent(covering), percent(facingAway), percent(outside), percent(nearClipped));
    std::printf("                chunks with nothing seen: %llu (%.1f%% of the triangles); chunks with under 5%% seen: %llu (%.1f%%)\n",
                static_cast<unsigned long long>(chunksWithoutSeen), percent(trianglesInThem), static_cast<unsigned long long>(chunksFewSeen),
                percent(trianglesInFew));
    std::printf("                coarse depth test (this frame's depth): chunks take out %.1f%% of the triangles (%llu seen ones wrongly), %zu clusters of %u quads take out "
                "%.1f%% (%llu seen ones wrongly)\n",
                percent(culledByChunks), static_cast<unsigned long long>(seenInCulledChunks), clusters.size(), CLUSTER_QUADS, percent(culledByClusters),
                static_cast<unsigned long long>(seenInCulledClusters));
  }
  return 0;
}
