// Offline checks of the CPU side of the engine, with no window and no GPU: the world generator, the chunk mesher and the search of the caves'
// culling (ChunkVisibility). It generates the terrain around a point, meshes it, loads the search's grid the way World does, and prints how long
// each part took (CPU time, which is what counts while something else uses the machine) and a hash of what each made. Two builds that print the
// same hashes made the same blocks, the same meshes and the same search results, so a change that is meant to be only faster can be proven to
// be (run it before and after, with the same arguments).
//
//   cpu_check [radiusInChunks=60] [repeat=20] [centerX=200] [centerY=511] [only=all|gen|mesh]
//
// The terrain is the game's (seed 1337, 8 chunks tall); the radius is the view distance (the game's default is 96). Threads: the environment
// variable CPU_CHECK_THREADS (default a quarter of the machine's, at least 2).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "Blocks.hpp"
#include "Engine/Chunk.hpp"
#include "Engine/ChunkMesher.hpp"
#include "Engine/ChunkVisibility.hpp"
#include "Engine/Frustum.hpp"
#include "WorldGenerator.hpp"

namespace {

constexpr int LAYERS = 8;

struct ChunkKeyHash {
  std::size_t operator()(glm::ivec3 const &c) const {
    return static_cast<std::size_t>(c.x) * 73856093u ^ static_cast<std::size_t>(c.y) * 19349663u ^ static_cast<std::size_t>(c.z) * 83492791u;
  }
};

double wallSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The CPU time this process has used, in seconds (all threads).
double cpuSeconds() {
#ifdef _WIN32
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  auto seconds = [](FILETIME const &time) {
    return static_cast<double>((static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime) * 1e-7;
  };
  return seconds(kernel) + seconds(user);
#else
  return static_cast<double>(std::clock()) / CLOCKS_PER_SEC;
#endif
}

// Call `work(i)` for i in [0, count) from a few threads.
template <typename Work> void parallelFor(std::size_t count, Work work) {
  unsigned threads = std::max(2u, std::thread::hardware_concurrency() / 4);
  if (char const *forced = std::getenv("CPU_CHECK_THREADS")) {
    threads = static_cast<unsigned>(std::max(1, std::atoi(forced)));
  }
  std::atomic<std::size_t> next{0};
  std::vector<std::thread> pool;
  for (unsigned t = 0; t < threads; ++t) {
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

uint64_t hashBytes(uint64_t hash, void const *data, std::size_t size) {
  auto const *bytes = static_cast<unsigned char const *>(data);
  for (std::size_t i = 0; i < size; ++i) {
    hash = (hash ^ bytes[i]) * 1099511628211ull;
  }
  return hash;
}

constexpr uint64_t HASH_START = 1469598103934665603ull;

template <typename T> uint64_t hashVector(uint64_t hash, std::vector<T> const &values) {
  std::size_t const count = values.size();
  hash = hashBytes(hash, &count, sizeof count);
  return hashBytes(hash, values.data(), count * sizeof(T));
}

// Everything a mesh holds that the renderer uses.
uint64_t hashMeshes(ChunkMeshes const &meshes) {
  uint64_t hash = HASH_START;
  for (MeshData const *mesh : {&meshes.opaque, &meshes.translucent, &meshes.plants}) {
    hash = hashVector(hash, mesh->vertices);
    hash = hashVector(hash, mesh->indices);
    hash = hashBytes(hash, &mesh->positionUnit, sizeof mesh->positionUnit);
  }
  hash = hashBytes(hash, meshes.opaqueGroups.data(), sizeof(meshes.opaqueGroups));
  for (OpaquePart const &part : meshes.regionParts) {
    hash = hashVector(hash, part.mesh.vertices);
    hash = hashVector(hash, part.mesh.indices);
    hash = hashBytes(hash, part.groups.data(), sizeof(part.groups));
  }
  hash = hashBytes(hash, &meshes.regions.count, sizeof meshes.regions.count);
  hash = hashBytes(hash, meshes.regions.faceTiles.data(), sizeof(meshes.regions.faceTiles));
  hash = hashBytes(hash, &meshes.bounds, sizeof meshes.bounds);
  hash = hashBytes(hash, &meshes.waterLevels, sizeof meshes.waterLevels);
  return hash;
}

} // namespace

int main(int argc, char **argv) {
  int const radius = argc > 1 ? std::atoi(argv[1]) : 60;
  int const repeat = argc > 2 ? std::max(1, std::atoi(argv[2])) : 20;
  glm::vec2 const center(argc > 3 ? static_cast<float>(std::atof(argv[3])) : 200.0f, argc > 4 ? static_cast<float>(std::atof(argv[4])) : 511.0f);
  std::string const only = argc > 5 ? argv[5] : "all";
  glm::ivec2 const centerColumn(static_cast<int>(std::floor(center.x / CHUNK_SIZE)), static_cast<int>(std::floor(center.y / CHUNK_SIZE)));

  WorldGenerator const generator(1337, LAYERS * CHUNK_SIZE);
  std::vector<BlockType> const blockTypes = makeBlockTypes();

  // The terrain: every column within the radius.
  std::vector<glm::ivec2> columns;
  for (int y = -radius; y <= radius; ++y) {
    for (int x = -radius; x <= radius; ++x) {
      columns.push_back(centerColumn + glm::ivec2(x, y));
    }
  }
  double wall = wallSeconds();
  double cpu = cpuSeconds();
  std::vector<std::vector<std::optional<Chunk>>> generated(columns.size());
  parallelFor(columns.size(), [&](std::size_t i) { generated[i] = generator.generateColumn(columns[i], LAYERS); });
  std::unordered_map<glm::ivec3, Chunk const *, ChunkKeyHash> chunks;
  uint64_t blocksHash = HASH_START;
  for (std::size_t i = 0; i < columns.size(); ++i) {
    for (std::size_t z = 0; z < generated[i].size(); ++z) {
      blocksHash = (blocksHash ^ (generated[i][z] ? 0x9Eu : 0x51u)) * 1099511628211ull;
      if (generated[i][z]) {
        chunks[{columns[i].x, columns[i].y, static_cast<int>(z)}] = &*generated[i][z];
        for (BlockId id : generated[i][z]->getBlocks()) {
          blocksHash = (blocksHash ^ static_cast<uint64_t>(id)) * 1099511628211ull;
        }
      }
    }
  }
  std::printf("generation: %zu columns, %zu chunks, %.2f s wall, %.2f s CPU, blocks hash %016llx\n", columns.size(), chunks.size(), wallSeconds() - wall,
              cpuSeconds() - cpu, static_cast<unsigned long long>(blocksHash));

  // What the far terrain and the land's colors say on a grid (they go through the same noise).
  {
    uint64_t farHash = HASH_START;
    for (int j = -100; j < 100; ++j) {
      for (int i = -100; i < 100; ++i) {
        int const x = static_cast<int>(center.x) + i * 37;
        int const y = static_cast<int>(center.y) + j * 41;
        auto const distant = generator.sampleFar(x, y);
        farHash = hashBytes(farHash, &distant.height, sizeof distant.height);
        farHash = hashBytes(farHash, &distant.color, sizeof distant.color);
        auto const tints = generator.landTints(x, y);
        farHash = hashBytes(farHash, &tints, sizeof tints);
      }
    }
    std::printf("far samples and land tints on a grid: hash %016llx\n", static_cast<unsigned long long>(farHash));
  }
  if (only == "gen") {
    return 0;
  }

  // The meshes of the chunks that have all their neighbours (the ones at the edge of what was generated are left out).
  std::vector<std::pair<glm::ivec3, Chunk const *>> list(chunks.begin(), chunks.end());
  std::vector<ChunkRegions> regions(list.size(), ChunkRegions::unknown());
  std::vector<uint8_t> meshed(list.size(), 0);
  std::vector<uint64_t> meshHashes(list.size(), 0);
  std::vector<uint64_t> triangleCounts(list.size(), 0);
  std::vector<uint64_t> opaqueTriangleCounts(list.size(), 0);
  std::vector<uint64_t> shadowTriangleCounts(list.size(), 0);
  wall = wallSeconds();
  cpu = cpuSeconds();
  parallelFor(list.size(), [&](std::size_t i) {
    glm::ivec3 const coord = list[i].first;
    if (std::abs(coord.x - centerColumn.x) >= radius || std::abs(coord.y - centerColumn.y) >= radius) {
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
    ChunkMeshes const meshes = meshChunk(*list[i].second, blockTypes, neighbours, nullptr, glm::ivec2(coord.x, coord.y) * CHUNK_SIZE);
    regions[i] = meshes.regions;
    meshHashes[i] = hashMeshes(meshes);
    triangleCounts[i] = (meshes.opaque.indices.size() + meshes.translucent.indices.size() + meshes.plants.indices.size()) / 3;
    // (The faces of opaque blocks all told, and the same merged for the sun's shadow map.)
    opaqueTriangleCounts[i] = meshes.opaque.indices.size() / 3;
    for (OpaquePart const &part : meshes.regionParts) {
      opaqueTriangleCounts[i] += part.mesh.indices.size() / 3;
    }
    shadowTriangleCounts[i] = meshes.shadow.indices.size() / 3;
    meshed[i] = 1;
  });
  {
    uint64_t meshesHash = HASH_START;
    uint64_t triangles = 0;
    std::size_t meshedCount = 0;
    for (std::size_t i = 0; i < list.size(); ++i) {
      meshesHash = (meshesHash ^ meshHashes[i]) * 1099511628211ull;
      triangles += triangleCounts[i];
      meshedCount += meshed[i];
    }
    std::printf("meshing: %zu chunks, %.2f s wall, %.2f s CPU, %llu triangles, meshes hash %016llx\n", meshedCount, wallSeconds() - wall,
                cpuSeconds() - cpu, static_cast<unsigned long long>(triangles), static_cast<unsigned long long>(meshesHash));
    uint64_t opaqueTriangles = 0;
    uint64_t shadowTriangles = 0;
    for (std::size_t i = 0; i < list.size(); ++i) {
      opaqueTriangles += opaqueTriangleCounts[i];
      shadowTriangles += shadowTriangleCounts[i];
    }
    std::printf("  faces of opaque blocks: %llu triangles; merged for the sun's shadow map: %llu (%.1f%%)\n", static_cast<unsigned long long>(opaqueTriangles),
                static_cast<unsigned long long>(shadowTriangles),
                opaqueTriangles > 0 ? 100.0 * static_cast<double>(shadowTriangles) / static_cast<double>(opaqueTriangles) : 0.0);
  }
  if (only == "mesh") {
    return 0;
  }

  // The search of the caves' culling, filled as World fills it: the meshed chunks, and open air where there is no chunk and in the sky layer.
  ChunkVisibility visibility;
  visibility.configure(radius, LAYERS);
  for (std::size_t i = 0; i < list.size(); ++i) {
    if (meshed[i]) {
      visibility.setChunk(list[i].first, regions[i]);
    }
  }
  for (glm::ivec2 const &column : columns) {
    if (std::abs(column.x - centerColumn.x) >= radius || std::abs(column.y - centerColumn.y) >= radius) {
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
      {"overhead 800 b", {center.x - 300.0f, center.y + 200.0f, 800.0f}, {center.x + 200.0f, center.y - 100.0f, 27.0f}},
      {"middle 220", {center.x, center.y - 250.0f, 220.0f}, {center.x, center.y + 200.0f, 27.0f}},
      {"low 45", {center.x, center.y - 120.0f, 45.0f}, {center.x, center.y + 300.0f, 30.0f}},
      {"low 45 turned", {center.x + 60.0f, center.y, 45.0f}, {center.x - 300.0f, center.y - 100.0f, 30.0f}},
  };
  uint64_t allSearches = HASH_START;
  for (Camera const &camera : cameras) {
    glm::mat4 const view = glm::lookAt(camera.eye, camera.target, glm::vec3(0.0f, 0.0f, 1.0f));
    glm::mat4 projection = glm::perspective(glm::radians(45.0f), 2560.0f / 1331.0f, 0.5f, 5000.0f);
    projection[1][1] *= -1.0f; // (as the game's camera does, for Vulkan)
    Frustum const frustum(projection * view);
    glm::ivec3 const eyeChunk = glm::ivec3(glm::floor(camera.eye / static_cast<float>(CHUNK_SIZE)));
    bool searched = false;
    double best = 1e9;
    for (int r = 0; r < repeat; ++r) {
      double const start = wallSeconds();
      searched = visibility.search(eyeChunk, frustum, false);
      best = std::min(best, wallSeconds() - start);
    }
    if (!searched) {
      // (search() only starts from a chunk it knows: with a small radius the cameras, placed by blocks around the middle, are outside.)
      std::printf("search %-15s skipped: the camera is outside the generated area (raise the radius)\n", camera.name);
      continue;
    }
    // What the last search reached, over every meshed chunk.
    uint64_t hash = HASH_START;
    std::size_t visible = 0;
    for (std::size_t i = 0; i < list.size(); ++i) {
      if (meshed[i]) {
        bool const reached = visibility.isVisible(list[i].first);
        visible += reached;
        uint8_t const regionBits = visibility.reachedRegions(list[i].first);
        hash = hashBytes(hash, &reached, sizeof reached);
        hash = hashBytes(hash, &regionBits, sizeof regionBits);
      }
    }
    allSearches = hashBytes(allSearches, &hash, sizeof hash);
    std::printf("search %-15s ok     best %.3f ms, %zu chunks reached, hash %016llx\n", camera.name, best * 1000.0, visible,
                static_cast<unsigned long long>(hash));
  }
  std::printf("all searches: hash %016llx\n", static_cast<unsigned long long>(allSearches));
  return 0;
}
