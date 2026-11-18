/**
 * @file
 * @brief Spike S3 (Docs/ENGINE_PLAN.md section 8.1): does the threading model (A4) scale, and are generation and meshing the same
 * bits at any thread count? Throwaway: it answers that and is deleted.
 *
 * A grid of columns of the terrain slice (Terrain.hpp) is generated and then meshed with the real mesher of `vibe-coded`
 * (Reference/), on the engine's `jobs::JobSystem`, in two ways: `parallelFor` over the work, and one `submit` per piece of it,
 * which is how streaming will use the pool and the only way that goes through the queue's one mutex for every piece (a
 * `parallelFor` hands its pieces out with an atomic counter and queues one job per worker). Every chunk's result goes to a
 * slot of its own, a hash is made of each slot, and the hashes are combined in chunk order, so a run is one number for the
 * generation and one for the meshes, whatever the number of workers, the piece size or the way of submitting.
 *
 * What it prints: the determinism matrix (every run against the single-thread reference run), the scaling curve, the effect
 * of the piece size, and what handing out a piece costs (empty jobs). The report is the tool's product, so it goes to
 * standard output and not to the log. The exit code is 1 if any hash differs, or differs from `--expect-*`.
 *
 * Timings mean something only in a Release build. Run it (the defaults are what the plan's numbers come from: radius 16, seed 1337,
 * centred on column 0,0, best of 5; a full report takes about 40 s):
 *   cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DENGINE_BUILD_SPIKES=ON
 *   cmake --build build --target spike_s3 && build/Spikes/S3/spike_s3
 * Options: --radius N, --repeats N, --workers a,b,c, --grain N (chunks per piece of the scaling table), --seed N, --centre X,Y,
 * --sweep-workers N, --no-sweep, --no-probe, --no-graph, --expect-generation HEX, --expect-mesh HEX, --generator FILE (generate the columns
 * from a generator document, Docs/adr/014-generation-graph.md, instead of `s3::generateColumn`: `Spikes/S3/s3.generator.json` gives the same hashes).
 *
 * The task graph of the job system (Docs/adr/007-task-graph-and-budgets.md) is run on the same work and held to the same hashes:
 * generation of every column and meshing of every chunk as one graph, the edges coming from what each node reads and writes.
 */
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <vector>

#include "Gen/Generator.hpp"
#include "Jobs/JobSystem.hpp"
#include "Jobs/TaskGraph.hpp"
#include "Math/Hash.hpp"
#include "Serialization/Convert.hpp"
#include "Terrain.hpp"

static_assert(std::has_unique_object_representations_v<Vertex>, "a vertex is hashed as its bytes, so it must have no padding");

namespace {

using Clock = std::chrono::steady_clock;

double millisecondsSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void say(std::string const &text) { std::cout << text << '\n'; }

/** @brief How the work is handed to the pool. */
enum class Strategy { ParallelFor, Submit };

/** @brief What the command line asked for. */
struct Options {
  /** @brief The grid is (2 * radius + 1)^2 columns. */
  int radius = 16;
  /** @brief Each timing is the best of this many runs. */
  int repeats = 5;
  std::vector<unsigned> workers = {0, 1, 2, 3, 4, 6, 8, 12, 16};
  /** @brief How many chunks a piece of the meshing is. */
  std::size_t grain = 8;
  std::uint32_t seed = 1337;
  /** @brief The column the grid is centred on. */
  glm::ivec2 centre{0, 0};
  std::optional<std::uint64_t> expectGeneration;
  std::optional<std::uint64_t> expectMesh;
  bool sweep = true;
  bool probe = true;
  /** @brief Also run generation and meshing as a task graph (Docs/adr/007-task-graph-and-budgets.md). */
  bool graph = true;
  /** @brief How many workers the piece-size sweep runs with. */
  unsigned sweepWorkers = 8;
  /** @brief A generator document (Docs/adr/014-generation-graph.md) to generate the columns with instead of `s3::generateColumn`; empty for the hand-written one. */
  std::string generatorFile;
  /** @brief The document of `generatorFile`, compiled (made by `main`, once). */
  std::shared_ptr<gen::Generator const> generator;
};

/** @brief What a chunk's meshes came to, for the report. */
struct ChunkStats {
  std::uint32_t vertices = 0;
  std::uint32_t triangles = 0;
  std::uint32_t shadowTriangles = 0;
};

/** @brief The grid of columns and the places where the jobs put their results, one slot to each piece of work. */
struct World {
  int side = 0;
  /** @brief The coordinate, in columns, of slot 0. */
  glm::ivec2 first{0, 0};
  std::uint32_t seed = 0;
  std::vector<s3::Column> columns;
  std::vector<s3::ColumnInfo> infos;
  std::vector<std::uint64_t> columnHashes;
  std::vector<std::uint64_t> chunkHashes;
  std::vector<ChunkStats> chunkStats;
  std::vector<BlockType> blockTypes;
  /** @brief The compiled document of `--generator`, or null for the hand-written generator. */
  std::shared_ptr<gen::Generator const> generator;

  std::size_t columnCount() const { return columns.size(); }
  std::size_t chunkCount() const { return columns.size() * s3::columnLayers; }
};

World makeWorld(Options const &options) {
  World world;
  world.side = 2 * options.radius + 1;
  world.first = options.centre - glm::ivec2(options.radius);
  world.seed = options.seed;
  auto const columns = static_cast<std::size_t>(world.side) * static_cast<std::size_t>(world.side);
  world.columns.resize(columns);
  world.infos.resize(columns);
  world.columnHashes.resize(columns);
  world.chunkHashes.resize(columns * s3::columnLayers);
  world.chunkStats.resize(columns * s3::columnLayers);
  world.blockTypes = s3::makeBlockTypes();
  world.generator = options.generator;
  return world;
}

glm::ivec2 columnCoordinate(World const &world, std::size_t index) {
  auto const side = static_cast<std::size_t>(world.side);
  return world.first + glm::ivec2(static_cast<int>(index % side), static_cast<int>(index / side));
}

/** @brief The 26 chunks around a chunk of the grid; one outside the grid, above it or below it is missing (air). */
ChunkNeighbours neighboursOf(World const &world, std::size_t column, int layer) noexcept {
  ChunkNeighbours neighbours{};
  int const columnX = static_cast<int>(column % static_cast<std::size_t>(world.side));
  int const columnY = static_cast<int>(column / static_cast<std::size_t>(world.side));
  for (glm::ivec3 const &offset : CHUNK_NEIGHBOUR_OFFSETS) {
    int const x = columnX + offset.x;
    int const y = columnY + offset.y;
    int const z = layer + offset.z;
    if (x < 0 || y < 0 || x >= world.side || y >= world.side || z < 0 || z >= s3::columnLayers) {
      continue;
    }
    auto const index = static_cast<std::size_t>(y) * static_cast<std::size_t>(world.side) + static_cast<std::size_t>(x);
    neighbours[chunkNeighbourIndex(offset)] = &world.columns[index][static_cast<std::size_t>(z)];
  }
  return neighbours;
}

void addBytes(math::Hasher64 &hasher, void const *data, std::size_t size) noexcept {
  if (size != 0) {
    hasher.update(data, size);
  }
}

template <typename T> void addVector(math::Hasher64 &hasher, std::vector<T> const &values) noexcept {
  hasher.add(static_cast<std::uint64_t>(values.size()));
  addBytes(hasher, values.data(), values.size() * sizeof(T));
}

void addMesh(math::Hasher64 &hasher, MeshData const &mesh) noexcept {
  addVector(hasher, mesh.vertices);
  addVector(hasher, mesh.indices);
  hasher.addFloat(mesh.positionUnit);
}

/** @brief A hash of everything a chunk's meshes hold (the meshes, the groups, the regions, the box, the water levels). */
std::uint64_t hashMeshes(ChunkMeshes const &meshes) noexcept {
  math::Hasher64 hasher;
  addMesh(hasher, meshes.opaque);
  addBytes(hasher, meshes.opaqueGroups.data(), sizeof meshes.opaqueGroups);
  addMesh(hasher, meshes.translucent);
  addMesh(hasher, meshes.plants);
  hasher.add(static_cast<std::uint64_t>(meshes.regionParts.size()));
  for (OpaquePart const &part : meshes.regionParts) {
    addMesh(hasher, part.mesh);
    addBytes(hasher, part.groups.data(), sizeof part.groups);
  }
  addMesh(hasher, meshes.shadow);
  addBytes(hasher, meshes.shadowGroups.data(), sizeof meshes.shadowGroups);
  hasher.add(meshes.regions.count);
  addBytes(hasher, meshes.regions.faceTiles.data(), sizeof meshes.regions.faceTiles);
  addBytes(hasher, &meshes.bounds, sizeof meshes.bounds);
  hasher.add(meshes.waterLevels);
  return hasher.digest();
}

ChunkStats statsOf(ChunkMeshes const &meshes) noexcept {
  ChunkStats stats;
  auto const count = [&stats](MeshData const &mesh) noexcept {
    stats.vertices += static_cast<std::uint32_t>(mesh.vertices.size());
    stats.triangles += static_cast<std::uint32_t>(mesh.indices.size() / 3);
  };
  count(meshes.opaque);
  count(meshes.translucent);
  count(meshes.plants);
  for (OpaquePart const &part : meshes.regionParts) {
    count(part.mesh);
  }
  stats.shadowTriangles = static_cast<std::uint32_t>(meshes.shadow.indices.size() / 3);
  return stats;
}

/** @brief The hash of a sequence of hashes, in order: the one number a phase comes to. */
std::uint64_t combine(std::vector<std::uint64_t> const &hashes) noexcept {
  math::Hasher64 hasher;
  hasher.add(static_cast<std::uint64_t>(hashes.size()));
  addBytes(hasher, hashes.data(), hashes.size() * sizeof(std::uint64_t));
  return hasher.digest();
}

/**
 * @brief Run body(i) for every i in [0, count), in pieces of `grain`, the way `strategy` says, and return when all is done.
 * The body writes only to the slot of its own index.
 */
template <typename Body>
void forEach(jobs::JobSystem &pool, Strategy strategy, std::size_t count, std::size_t grain, char const *label,
             Body const &body) {
  if (strategy == Strategy::ParallelFor) {
    pool.parallelFor(
        count, grain,
        [&body](std::size_t first, std::size_t last) noexcept {
          for (std::size_t i = first; i < last; ++i) {
            body(i);
          }
        },
        jobs::Priority::Normal, label);
    return;
  }
  jobs::JobGroup group;
  std::size_t const step = std::max<std::size_t>(grain, 1);
  for (std::size_t first = 0; first < count; first += step) {
    std::size_t const last = std::min(count, first + step);
    pool.submit(
        group,
        [&body, first, last]() noexcept {
          for (std::size_t i = first; i < last; ++i) {
            body(i);
          }
        },
        jobs::Priority::Normal, label);
  }
  pool.wait(group);
}

/** @brief The seconds that jobs of a label have run for in all, on every thread, since the pool was made. */
double busySeconds(jobs::JobSystem &pool, std::string_view label) {
  for (jobs::JobSystem::Stats::Kind const &kind : pool.sampleStats().kinds) {
    if (kind.label != nullptr && std::string_view(kind.label) == label) {
      return kind.totalSeconds;
    }
  }
  return 0.0;
}

/** @brief How long a phase took on the wall clock, and how long its jobs ran for in all (thread time). */
struct PhaseTiming {
  double milliseconds = 0.0;
  double busySeconds = 0.0;
};

template <typename Body>
PhaseTiming timed(jobs::JobSystem &pool, Strategy strategy, std::size_t count, std::size_t grain, char const *label,
                  Body const &body) {
  double const busyBefore = busySeconds(pool, label);
  auto const start = Clock::now();
  forEach(pool, strategy, count, grain, label, body);
  double const milliseconds = millisecondsSince(start);
  return {milliseconds, busySeconds(pool, label) - busyBefore};
}

/** @brief The column through the generator document: the same blocks, from fields evaluated in batches and column rules (Docs/adr/014-generation-graph.md). */
s3::ColumnInfo generateWithDocument(gen::Generator const &generator, glm::ivec2 coordinate, std::uint32_t seed, s3::Column &column) noexcept {
  for (Chunk &chunk : column) {
    chunk.fill(s3::Air);
  }
  gen::ColumnRequest request;
  request.originX = static_cast<std::int64_t>(coordinate.x) * CHUNK_SIZE;
  request.originY = static_cast<std::int64_t>(coordinate.y) * CHUNK_SIZE;
  request.width = CHUNK_SIZE;
  request.seed = seed;
  gen::ColumnStats const stats = gen::generateColumn(generator, request, [&column](int x, int y, int z, std::uint32_t block) noexcept {
    column[static_cast<std::size_t>(z / CHUNK_SIZE)].setBlock(x, y, z % CHUNK_SIZE, static_cast<BlockId>(block));
  });
  s3::ColumnInfo info;
  info.lowest = stats.lowest;
  info.highest = stats.highest;
  info.caveBlocks = stats.caveBlocks;
  return info;
}

/** @brief Generate one column and hash it. */
void generateOne(World &world, std::size_t index) noexcept {
  s3::Column &column = world.columns[index];
  world.infos[index] = world.generator ? generateWithDocument(*world.generator, columnCoordinate(world, index), world.seed, column)
                                       : s3::generateColumn(columnCoordinate(world, index), world.seed, column);
  math::Hasher64 hasher;
  for (Chunk const &chunk : column) {
    addBytes(hasher, chunk.getBlocks().data(), chunk.getBlocks().size());
  }
  world.columnHashes[index] = hasher.digest();
}

/** @brief Mesh one chunk of the grid, with the neighbours it has, and hash what comes out. */
void meshOne(World &world, LandTintSampler const &sampler, std::size_t index) noexcept {
  std::size_t const column = index / s3::columnLayers;
  int const layer = static_cast<int>(index % s3::columnLayers);
  ChunkNeighbours const neighbours = neighboursOf(world, column, layer);
  glm::ivec2 const origin = columnCoordinate(world, column) * CHUNK_SIZE;
  ChunkMeshes const meshes =
      meshChunk(world.columns[column][static_cast<std::size_t>(layer)], world.blockTypes, neighbours, &sampler, origin);
  world.chunkHashes[index] = hashMeshes(meshes);
  world.chunkStats[index] = statsOf(meshes);
}

LandTintSampler makeSampler(World const &world) {
  return [seed = world.seed](int x, int y) { return s3::landTints(x, y, seed); };
}

/** @brief Generate every column and hash it. */
PhaseTiming generate(World &world, jobs::JobSystem &pool, Strategy strategy, std::size_t grain) {
  auto const body = [&world](std::size_t index) noexcept { generateOne(world, index); };
  return timed(pool, strategy, world.columnCount(), grain, "s3.generate", body);
}

/** @brief Mesh every chunk of the grid, with the neighbours it has, and hash what comes out. */
PhaseTiming mesh(World &world, jobs::JobSystem &pool, Strategy strategy, std::size_t grain) {
  LandTintSampler const sampler = makeSampler(world);
  auto const body = [&world, &sampler](std::size_t index) noexcept { meshOne(world, sampler, index); };
  char const *const label = strategy == Strategy::ParallelFor ? "s3.mesh.parallel_for" : "s3.mesh.submit";
  return timed(pool, strategy, world.chunkCount(), grain, label, body);
}

/**
 * @brief The same work as a task graph (Docs/adr/007-task-graph-and-budgets.md): a node generates a column and declares that it
 * writes it, a node meshes and declares that it reads the columns around it (the 3 x 3 of the grid, the layers being inside
 * the column), and the graph finds the rest. There is no wait between the generation and the meshing: a chunk is meshed as soon
 * as the columns around it are done, while others are still being generated. The nodes are added in the order of the flat run,
 * all the generation and then all the meshing, which is the reference result. Two granularities: a node for each chunk (about
 * the size of a `submit` of the flat run) and a node for each column (its eight layers one after another).
 */
struct Graphs {
  Graphs(World &world, LandTintSampler const &samplerToUse) : sampler(samplerToUse) {
    build(world, chunkNodes, false);
    build(world, columnNodes, true);
  }

  void build(World &world, jobs::TaskGraph &graph, bool nodePerColumn) {
    auto const key = [](std::size_t column) -> jobs::ResourceKey { return column + 1; }; // any number is a key
    for (std::size_t column = 0; column < world.columnCount(); ++column) {
      graph.add("s3.graph.generate", [&world, column]() noexcept { generateOne(world, column); }, jobs::Priority::Normal,
                {jobs::Access::write(key(column))});
    }
    std::vector<jobs::Access> reads;
    for (std::size_t column = 0; column < world.columnCount(); ++column) {
      reads.clear();
      int const x = static_cast<int>(column % static_cast<std::size_t>(world.side));
      int const y = static_cast<int>(column / static_cast<std::size_t>(world.side));
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          if (x + dx >= 0 && y + dy >= 0 && x + dx < world.side && y + dy < world.side) {
            reads.push_back(jobs::Access::read(
                key(static_cast<std::size_t>(y + dy) * static_cast<std::size_t>(world.side) + static_cast<std::size_t>(x + dx))));
          }
        }
      }
      if (nodePerColumn) {
        graph.add("s3.graph.mesh_column", [this, &world, column]() noexcept {
          for (std::size_t layer = 0; layer < s3::columnLayers; ++layer) {
            meshOne(world, sampler, column * s3::columnLayers + layer);
          }
        }, jobs::Priority::Normal, std::span<jobs::Access const>(reads));
      } else {
        for (std::size_t layer = 0; layer < s3::columnLayers; ++layer) {
          graph.add("s3.graph.mesh", [this, &world, index = column * s3::columnLayers + layer]() noexcept {
            meshOne(world, sampler, index);
          }, jobs::Priority::Normal, std::span<jobs::Access const>(reads));
        }
      }
    }
  }

  LandTintSampler const &sampler;
  jobs::TaskGraph chunkNodes;
  jobs::TaskGraph columnNodes;
};

/** @brief Run a graph over a world whose results were cleared, the way a timed phase is. */
PhaseTiming runGraph(World &world, jobs::TaskGraph &graph, jobs::JobSystem &pool) {
  std::ranges::fill(world.columnHashes, 0);
  std::ranges::fill(world.chunkHashes, 0);
  auto const busy = [&pool] {
    return busySeconds(pool, "s3.graph.generate") + busySeconds(pool, "s3.graph.mesh") + busySeconds(pool, "s3.graph.mesh_column");
  };
  double const busyBefore = busy();
  auto const start = Clock::now();
  jobs::RunResult const result = graph.run(pool);
  double const milliseconds = millisecondsSince(start);
  if (result.skipped != 0 || result.executed != graph.size()) {
    say(std::format("spike_s3: a graph run executed {} of {} nodes", result.executed, graph.size()));
  }
  return {milliseconds, busy() - busyBefore};
}

/** @brief The numbers every run is held against. */
struct Reference {
  std::uint64_t generation = 0;
  std::uint64_t mesh = 0;
};

/** @brief The runs whose hash was not the reference's. */
struct Failures {
  std::vector<std::string> messages;
  void check(std::string_view what, std::uint64_t got, std::uint64_t want) {
    if (got != want) {
      messages.push_back(std::format("{}: {:016x}, expected {:016x}", what, got, want));
    }
  }
};

/** @brief The best and the worst of several runs of one phase, and the busy share of the best. */
struct Best {
  double milliseconds = std::numeric_limits<double>::infinity();
  double worst = 0.0;
  /** @brief Thread time of the best run, over the wall clock time times the threads that took part (workers + the caller). */
  double busyShare = 0.0;

  void add(PhaseTiming const &timing, unsigned workers) {
    worst = std::max(worst, timing.milliseconds);
    if (timing.milliseconds < milliseconds) {
      milliseconds = timing.milliseconds;
      busyShare = timing.busySeconds * 1000.0 / (timing.milliseconds * (workers + 1.0));
    }
  }
};

/** @brief The phases of a pool of one size, each the best of the runs. */
struct Row {
  unsigned workers = 0;
  Best generate;
  Best meshParallelFor;
  Best meshSubmit;
  /** @brief Generation and then meshing, timed together in each run (not the sum of the best of each), the way the graph is. */
  Best flatParallelFor;
  Best flatSubmit;
  /** @brief Generation and meshing as one task graph, a node for each chunk and a node for each column. */
  Best graphChunks;
  Best graphColumns;
};

Row measureRow(World &world, Graphs *graphs, unsigned workers, Options const &options, Reference const &reference,
               Failures &failures) {
  Row row;
  row.workers = workers;
  jobs::JobSystem pool(workers);
  for (int repeat = 0; repeat < options.repeats; ++repeat) {
    PhaseTiming const generation = generate(world, pool, Strategy::ParallelFor, 1);
    row.generate.add(generation, workers);
    failures.check(std::format("{} workers: generation", workers), combine(world.columnHashes), reference.generation);
    PhaseTiming const byParallelFor = mesh(world, pool, Strategy::ParallelFor, options.grain);
    row.meshParallelFor.add(byParallelFor, workers);
    failures.check(std::format("{} workers: meshes by parallelFor", workers), combine(world.chunkHashes), reference.mesh);
    PhaseTiming const bySubmit = mesh(world, pool, Strategy::Submit, options.grain);
    row.meshSubmit.add(bySubmit, workers);
    failures.check(std::format("{} workers: meshes by submit", workers), combine(world.chunkHashes), reference.mesh);
    row.flatParallelFor.add({generation.milliseconds + byParallelFor.milliseconds, generation.busySeconds + byParallelFor.busySeconds},
                            workers);
    row.flatSubmit.add({generation.milliseconds + bySubmit.milliseconds, generation.busySeconds + bySubmit.busySeconds}, workers);
    if (graphs != nullptr) {
      row.graphChunks.add(runGraph(world, graphs->chunkNodes, pool), workers);
      failures.check(std::format("{} workers: generation in a graph of chunks", workers), combine(world.columnHashes), reference.generation);
      failures.check(std::format("{} workers: meshes in a graph of chunks", workers), combine(world.chunkHashes), reference.mesh);
      row.graphColumns.add(runGraph(world, graphs->columnNodes, pool), workers);
      failures.check(std::format("{} workers: generation in a graph of columns", workers), combine(world.columnHashes), reference.generation);
      failures.check(std::format("{} workers: meshes in a graph of columns", workers), combine(world.chunkHashes), reference.mesh);
    }
  }
  return row;
}

std::string cell(Best const &best, Best const &baseline) {
  return std::format("{:>9.1f} {:>5.2f}x {:>4.0f}%", best.milliseconds, baseline.milliseconds / best.milliseconds,
                     best.busyShare * 100.0);
}

void printScaling(std::vector<Row> const &rows) {
  say("\nScaling: best of the runs, in ms; speedup against the pool of zero workers (the reference single-thread run); busy is\n"
      "the jobs' thread time over wall time x (workers + the calling thread, which also runs jobs).");
  say("workers threads |      generate (parallelFor) |     mesh (parallelFor)     |       mesh (submit)");
  for (Row const &row : rows) {
    say(std::format("{:>7} {:>7} | {} | {} | {}", row.workers, row.workers + 1, cell(row.generate, rows.front().generate),
                    cell(row.meshParallelFor, rows.front().meshParallelFor),
                    cell(row.meshSubmit, rows.front().meshSubmit)));
  }
}

void printGraphs(std::vector<Row> const &rows, Graphs const &graphs, double compileMilliseconds) {
  say(std::format("\nTask graph (ADR 007): generation and meshing as one graph, so that a chunk is meshed as soon as the columns around it are\n"
                  "done. {} nodes and {} edges for a node for each chunk ({} nodes, {} edges for a node for each column), compiled in {:.1f} ms\n"
                  "(once). The flat columns are the generation and then the meshing (parallelFor, and one submit for each chunk) timed\n"
                  "together in each run; ms, speedup against the pool of zero workers of the same column, busy as above.",
                  graphs.chunkNodes.size(), graphs.chunkNodes.edgeCount(), graphs.columnNodes.size(), graphs.columnNodes.edgeCount(),
                  compileMilliseconds));
  say("workers threads |   flat, parallelFor    |  flat, submit per chunk | graph, node per chunk  | graph, node per column");
  for (Row const &row : rows) {
    say(std::format("{:>7} {:>7} | {} | {} | {} | {}", row.workers, row.workers + 1,
                    cell(row.flatParallelFor, rows.front().flatParallelFor), cell(row.flatSubmit, rows.front().flatSubmit),
                    cell(row.graphChunks, rows.front().graphChunks), cell(row.graphColumns, rows.front().graphColumns)));
  }
}

void printSweep(World &world, Options const &options, Reference const &reference, Failures &failures) {
  say(std::format("\nPiece size with {} workers (chunks per piece for the meshing, columns for the generation), best of {}, in ms:",
                  options.sweepWorkers, options.repeats));
  say("  grain | generate (parallelFor) | mesh (parallelFor) | mesh (submit) | pieces of meshing");
  jobs::JobSystem pool(options.sweepWorkers);
  for (std::size_t grain : {1u, 2u, 4u, 8u, 16u, 32u, 64u, 128u}) {
    Best generation;
    Best byParallelFor;
    Best bySubmit;
    for (int repeat = 0; repeat < options.repeats; ++repeat) {
      generation.add(generate(world, pool, Strategy::ParallelFor, grain), options.sweepWorkers);
      failures.check(std::format("grain {}: generation", grain), combine(world.columnHashes), reference.generation);
      byParallelFor.add(mesh(world, pool, Strategy::ParallelFor, grain), options.sweepWorkers);
      failures.check(std::format("grain {}: meshes by parallelFor", grain), combine(world.chunkHashes), reference.mesh);
      bySubmit.add(mesh(world, pool, Strategy::Submit, grain), options.sweepWorkers);
      failures.check(std::format("grain {}: meshes by submit", grain), combine(world.chunkHashes), reference.mesh);
    }
    say(std::format("{:>7} | {:>22.1f} | {:>18.1f} | {:>13.1f} | {:>8}", grain, generation.milliseconds, byParallelFor.milliseconds,
                    bySubmit.milliseconds, jobs::JobSystem::rangeCount(world.chunkCount(), grain)));
  }
}

/** @brief What handing out work costs, with jobs that do next to nothing: the ceiling of the queue. */
void printProbe(Options const &options) {
  say("\nCost of a piece with empty jobs (ns per piece, best of the runs; the wall clock time over the number of pieces):");
  say("workers | parallelFor, 2,000,000 pieces of one | submit, 200,000 jobs of one | graph, 200,000 independent nodes | "
      "graph, 2,000 nodes that make 100 ready each");
  constexpr std::size_t forCount = 2'000'000;
  constexpr std::size_t submitCount = 200'000;
  constexpr std::size_t fanRoots = 2'000;
  constexpr std::size_t fanOut = 100;
  std::vector<std::uint32_t> slots(forCount);
  auto const body = [&slots](std::size_t index) noexcept { slots[index] = static_cast<std::uint32_t>(index) * 2654435761u; };

  // The graphs of empty nodes: all roots (the caller submits them, like `submit`), and a fan-out where each of the roots makes
  // a hundred nodes ready when it finishes, so that the workers submit them (which is what a graph of real work does).
  jobs::TaskGraph independent;
  for (std::size_t i = 0; i < submitCount; ++i) {
    independent.add("s3.probe.graph", [&slots, i]() noexcept { slots[i] = static_cast<std::uint32_t>(i) * 2654435761u; });
  }
  jobs::TaskGraph fan;
  for (std::size_t root = 0; root < fanRoots; ++root) {
    fan.add("s3.probe.graph_fan", [&slots, root]() noexcept { slots[root] = static_cast<std::uint32_t>(root); }, jobs::Priority::Normal,
            {jobs::Access::write(root + 1)});
    for (std::size_t leaf = 0; leaf < fanOut; ++leaf) {
      std::size_t const i = fanRoots + root * fanOut + leaf;
      fan.add("s3.probe.graph_fan", [&slots, i]() noexcept { slots[i] = static_cast<std::uint32_t>(i) * 2654435761u; },
              jobs::Priority::Normal, {jobs::Access::read(root + 1)});
    }
  }
  independent.compile();
  fan.compile();
  double const fanNodes = static_cast<double>(fan.size());

  for (unsigned workers : {0u, 1u, 2u, 4u, 8u, 12u, 16u}) {
    jobs::JobSystem pool(workers);
    double forBest = std::numeric_limits<double>::infinity();
    double submitBest = std::numeric_limits<double>::infinity();
    double graphBest = std::numeric_limits<double>::infinity();
    double fanBest = std::numeric_limits<double>::infinity();
    for (int repeat = 0; repeat < options.repeats; ++repeat) {
      auto start = Clock::now();
      forEach(pool, Strategy::ParallelFor, forCount, 1, "s3.probe.parallel_for", body);
      forBest = std::min(forBest, millisecondsSince(start) * 1e6 / static_cast<double>(forCount));
      start = Clock::now();
      forEach(pool, Strategy::Submit, submitCount, 1, "s3.probe.submit", body);
      submitBest = std::min(submitBest, millisecondsSince(start) * 1e6 / static_cast<double>(submitCount));
      start = Clock::now();
      independent.run(pool);
      graphBest = std::min(graphBest, millisecondsSince(start) * 1e6 / static_cast<double>(independent.size()));
      start = Clock::now();
      fan.run(pool);
      fanBest = std::min(fanBest, millisecondsSince(start) * 1e6 / fanNodes);
    }
    say(std::format("{:>7} | {:>36.1f} | {:>29.1f} | {:>33.1f} | {:>43.1f}", workers, forBest, submitBest, graphBest, fanBest));
  }
}

void printWorld(World const &world) {
  std::uint64_t counts[s3::blockTypeCount] = {};
  std::uint64_t caves = 0;
  int lowest = std::numeric_limits<int>::max();
  int highest = 0;
  for (std::size_t i = 0; i < world.columnCount(); ++i) {
    for (Chunk const &chunk : world.columns[i]) {
      for (BlockId id : chunk.getBlocks()) {
        ++counts[id];
      }
    }
    caves += world.infos[i].caveBlocks;
    lowest = std::min(lowest, world.infos[i].lowest);
    highest = std::max(highest, world.infos[i].highest);
  }
  std::uint64_t const total = world.chunkCount() * CHUNK_VOLUME;
  auto const percent = [total](std::uint64_t n) { return 100.0 * static_cast<double>(n) / static_cast<double>(total); };
  say(std::format("blocks: stone {:.1f}%, dirt {:.1f}%, grass {:.1f}%, sand {:.1f}%, water {:.1f}%, snow {:.2f}%, plants {:.2f}%, caves {:.1f}%, "
                  "air in all {:.1f}%; ground from {} to {}",
                  percent(counts[s3::Stone]), percent(counts[s3::Dirt]), percent(counts[s3::Grass]), percent(counts[s3::Sand]),
                  percent(counts[s3::Water]), percent(counts[s3::Snow]), percent(counts[s3::TallGrass]), percent(caves),
                  percent(counts[s3::Air]), lowest, highest));
  ChunkStats sum;
  std::size_t empty = 0;
  for (ChunkStats const &stats : world.chunkStats) {
    sum.vertices += stats.vertices;
    sum.triangles += stats.triangles;
    sum.shadowTriangles += stats.shadowTriangles;
    empty += stats.triangles == 0 ? 1 : 0;
  }
  say(std::format("meshes: {} vertices, {} triangles ({} in the shadow meshes), {} of {} chunks have none", sum.vertices, sum.triangles,
                  sum.shadowTriangles, empty, world.chunkCount()));
}

std::optional<std::uint64_t> parseNumber(std::string_view text, int base = 10) {
  std::uint64_t value = 0;
  auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
  if (error != std::errc{} || end != text.data() + text.size()) {
    return std::nullopt;
  }
  return value;
}

/** @brief Read the command line; on a mistake, say what it was and return false. */
bool parseArguments(std::span<char const *const> arguments, Options &options) {
  auto const fail = [](std::string const &why) {
    say("spike_s3: " + why);
    return false;
  };
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    std::string_view const name = arguments[i];
    auto const value = [&]() -> std::optional<std::string_view> {
      if (i + 1 >= arguments.size()) {
        return std::nullopt;
      }
      return std::string_view(arguments[++i]);
    };
    if (name == "--no-sweep") {
      options.sweep = false;
      continue;
    }
    if (name == "--no-probe") {
      options.probe = false;
      continue;
    }
    if (name == "--no-graph") {
      options.graph = false;
      continue;
    }
    std::optional<std::string_view> const text = value();
    if (!text) {
      return fail(std::format("{} needs a value", name));
    }
    if (name == "--generator") {
      options.generatorFile = std::string(*text);
    } else if (name == "--radius" || name == "--repeats" || name == "--grain" || name == "--seed" || name == "--sweep-workers") {
      std::optional<std::uint64_t> const number = parseNumber(*text);
      if (!number || (name != "--seed" && *number == 0 && name != "--sweep-workers")) {
        return fail(std::format("{} needs a whole number above zero", name));
      }
      if (name == "--radius") {
        options.radius = static_cast<int>(std::min<std::uint64_t>(*number, 200));
      } else if (name == "--repeats") {
        options.repeats = static_cast<int>(std::min<std::uint64_t>(*number, 100));
      } else if (name == "--grain") {
        options.grain = static_cast<std::size_t>(*number);
      } else if (name == "--seed") {
        options.seed = static_cast<std::uint32_t>(*number);
      } else {
        options.sweepWorkers = static_cast<unsigned>(std::min<std::uint64_t>(*number, 256));
      }
    } else if (name == "--workers") {
      options.workers.clear();
      for (std::size_t from = 0; from <= text->size();) {
        std::size_t const comma = std::min(text->find(',', from), text->size());
        std::optional<std::uint64_t> const number = parseNumber(text->substr(from, comma - from));
        if (!number || *number > 256) {
          return fail("--workers needs numbers from 0 to 256 separated by commas");
        }
        options.workers.push_back(static_cast<unsigned>(*number));
        from = comma + 1;
      }
    } else if (name == "--centre") {
      std::size_t const comma = text->find(',');
      std::optional<std::uint64_t> x;
      std::optional<std::uint64_t> y;
      bool const negativeX = text->starts_with('-');
      std::string_view const rest = comma == std::string_view::npos ? std::string_view() : text->substr(comma + 1);
      bool const negativeY = rest.starts_with('-');
      if (comma != std::string_view::npos) {
        x = parseNumber(text->substr(negativeX ? 1 : 0, comma - (negativeX ? 1 : 0)));
        y = parseNumber(rest.substr(negativeY ? 1 : 0));
      }
      if (!x || !y) {
        return fail("--centre needs two whole numbers separated by a comma, such as -40,25");
      }
      options.centre = {negativeX ? -static_cast<int>(*x) : static_cast<int>(*x), negativeY ? -static_cast<int>(*y) : static_cast<int>(*y)};
    } else if (name == "--expect-generation" || name == "--expect-mesh") {
      std::optional<std::uint64_t> const number = parseNumber(*text, 16);
      if (!number) {
        return fail(std::format("{} needs a hexadecimal number", name));
      }
      (name == "--expect-generation" ? options.expectGeneration : options.expectMesh) = *number;
    } else {
      return fail(std::format("unknown option {}", name));
    }
  }
  return true;
}

/** @brief S3's blocks by the names a document uses (`Spikes/S3/s3.generator.json`). */
gen::Palette s3Palette() {
  gen::Palette palette;
  palette.add("air", s3::Air);
  palette.add("stone", s3::Stone);
  palette.add("dirt", s3::Dirt);
  palette.add("grass", s3::Grass);
  palette.add("sand", s3::Sand);
  palette.add("water", s3::Water);
  palette.add("snow", s3::Snow);
  palette.add("tallgrass", s3::TallGrass);
  return palette;
}

/** @brief Read, check and compile the document of `--generator`; on a problem, say what it was and return false. */
bool loadGenerator(Options &options) {
  std::ifstream file(options.generatorFile, std::ios::binary);
  if (!file) {
    say(std::format("spike_s3: cannot read the generator document {}", options.generatorFile));
    return false;
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  std::string const text = buffer.str();
  gen::GraphFile document;
  auto const read = serialization::loadJson(text, document, serialization::ParseLimits::trusted());
  if (!read) {
    say("spike_s3: " + serialization::format(read.error(), options.generatorFile, text));
    return false;
  }
  if (!read->ok()) {
    for (serialization::Issue const &issue : read->issues) {
      say("spike_s3: " + serialization::format(issue, options.generatorFile, text));
    }
    return false;
  }
  auto compiled = gen::compileGenerator(document, s3Palette());
  if (!compiled) {
    say(std::format("spike_s3: the generator document {} is refused:\n{}", options.generatorFile, compiled.error().text()));
    return false;
  }
  say(std::format("generator: {} ({} nodes, fields evaluated in batches) instead of s3::generateColumn", options.generatorFile, document.nodes.size()));
  options.generator = std::make_shared<gen::Generator const>(std::move(*compiled));
  return true;
}

} // namespace

int main(int argc, char **argv) {
  Options options;
  if (!parseArguments(std::span<char const *const>(argv + 1, static_cast<std::size_t>(argc - 1)), options)) {
    return 2;
  }
#ifndef NDEBUG
  say("NOTE: this is not an optimized build: the timings mean nothing, only the hashes do.");
#endif
  if (!options.generatorFile.empty() && !loadGenerator(options)) {
    return 2;
  }
  World world = makeWorld(options);
  say(std::format("spike S3: {} x {} columns of {} chunks = {} chunks, seed {}, centred on column {},{}; {} hardware threads, "
                  "the pool would take {} workers",
                  world.side, world.side, s3::columnLayers, world.chunkCount(), options.seed, options.centre.x, options.centre.y,
                  std::thread::hardware_concurrency(), jobs::JobSystem::recommendedWorkerCount()));

  Failures failures;
  Reference reference;
  {
    // The reference run: no workers, so everything runs on this thread, in order.
    jobs::JobSystem pool(0);
    generate(world, pool, Strategy::ParallelFor, 1);
    reference.generation = combine(world.columnHashes);
    mesh(world, pool, Strategy::ParallelFor, options.grain);
    reference.mesh = combine(world.chunkHashes);
  }
  printWorld(world);
  say(std::format("reference run (no workers): generation hash {:016x}, mesh hash {:016x}", reference.generation, reference.mesh));
  if (options.expectGeneration) {
    failures.check("generation against --expect-generation", reference.generation, *options.expectGeneration);
  }
  if (options.expectMesh) {
    failures.check("meshes against --expect-mesh", reference.mesh, *options.expectMesh);
  }

  // The graphs of the task-graph runs: built once, run as often as the rows ask, and held to the same hashes.
  LandTintSampler const sampler = makeSampler(world);
  std::unique_ptr<Graphs> graphs;
  double compileMilliseconds = 0.0;
  if (options.graph) {
    graphs = std::make_unique<Graphs>(world, sampler);
    auto const start = Clock::now();
    graphs->chunkNodes.compile();
    compileMilliseconds = millisecondsSince(start);
    graphs->columnNodes.compile();
  }

  std::vector<Row> rows;
  for (unsigned workers : options.workers) {
    rows.push_back(measureRow(world, graphs.get(), workers, options, reference, failures));
  }
  printScaling(rows);
  if (graphs) {
    printGraphs(rows, *graphs, compileMilliseconds);
  }
  if (options.sweep) {
    printSweep(world, options, reference, failures);
  }
  if (options.probe) {
    printProbe(options);
  }

  say("");
  if (failures.messages.empty()) {
    say("determinism: every run gave the reference's hashes");
    return 0;
  }
  say(std::format("determinism: {} runs DIFFERED", failures.messages.size()));
  for (std::string const &message : failures.messages) {
    say("  " + message);
  }
  return 1;
}
