#include "Engine/PerformanceLog.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <format>
#include <iostream>
#include <numeric>
#include <string_view>

namespace {

// The most frames kept in memory for the summary (a couple of hours at 60 frames a second). Past that the files
// keep growing but the statistics only cover the start.
constexpr std::size_t MAX_RECORDS = 500000;

std::string timestampForFileName() {
  std::time_t now = std::time(nullptr);
  std::tm const *local = std::localtime(&now);
  char text[32] = "unknown-time";
  if (local) {
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", local);
  }
  return text;
}

// Counters come in several integer types; this picks the CsvRow overload for whole numbers.
uint64_t asCount(uint64_t value) {
  return value;
}

} // namespace

PerformanceLog::CsvRow &PerformanceLog::CsvRow::add(char const *name, double value, int decimals) {
  if (!names.empty()) {
    line += ',';
  }
  names.push_back(name);
  std::format_to(std::back_inserter(line), "{:.{}f}", value, decimals);
  return *this;
}

PerformanceLog::CsvRow &PerformanceLog::CsvRow::add(char const *name, uint64_t value) {
  if (!names.empty()) {
    line += ',';
  }
  names.push_back(name);
  std::format_to(std::back_inserter(line), "{}", value);
  return *this;
}

PerformanceLog::CsvRow &PerformanceLog::CsvRow::add(char const *name, std::string_view text) {
  if (!names.empty()) {
    line += ',';
  }
  names.push_back(name);
  line += '"';
  for (char c : text) {
    if (c == '"') {
      line += '"';
    }
    line += c;
  }
  line += '"';
  return *this;
}

std::string PerformanceLog::CsvRow::header() const {
  std::string result;
  for (std::size_t i = 0; i < names.size(); ++i) {
    if (i > 0) {
      result += ',';
    }
    result += names[i];
  }
  return result;
}

PerformanceLog::~PerformanceLog() {
  stop(); // so that closing the game while recording still leaves a summary
}

bool PerformanceLog::start(std::filesystem::path const &directory, std::string const &newContext) {
  if (recording) {
    return true;
  }
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  prefix = (directory / ("perf-" + timestampForFileName())).string();
  framesPath = prefix + "-frames.csv";
  framesFile.open(framesPath);
  secondsFile.open(prefix + "-seconds.csv");
  if (!framesFile || !secondsFile) {
    framesFile.close();
    secondsFile.close();
    return false;
  }

  context = newContext;
  frameCount = 0;
  secondRows = 0;
  records.clear();
  recordsFull = false;
  startTime = Clock::now();
  secondStart = startTime;
  secondFrames = 0;
  secondFrameMsSum = 0.0;
  secondWorstMs = 0.0f;
  havePrevious = false;
  seenSequence = 0;
  generateLongestMs = 0.0;
  meshLongestMs = 0.0;
  workerBusySum = 0.0;
  workerCoreSum = 0.0;
  mainCpuSum = 0.0;
  rowsWithRates = 0;
  previousMainCpu = currentThreadCpuNanoseconds();
  recording = true;
  return true;
}

void PerformanceLog::stop() {
  if (!recording) {
    return;
  }
  recording = false;
  stopTime = Clock::now();
  framesFile.close();
  secondsFile.close();
  writeSummary();
  std::cout << "Performance log written: " << prefix << "-frames.csv, -seconds.csv and -summary.txt" << std::endl;
}

double PerformanceLog::getSeconds() const {
  if (frameCount == 0 && !recording) {
    return 0.0;
  }
  return std::chrono::duration<double>((recording ? Clock::now() : stopTime) - startTime).count();
}

void PerformanceLog::recordFrame(FrameTimings const &timings, RenderStats const &stats, SceneCounts const &scene,
                                 SystemReport const &system) {
  if (!recording) {
    return;
  }
  auto now = Clock::now();
  float time = std::chrono::duration<float>(now - startTime).count();
  float cpuWork = std::max(0.0f, timings.frameMs - stats.fenceWaitMs - stats.acquireWaitMs - stats.presentMs);
  bool haveGpu = stats.gpuMs >= 0.0f;
  float gpuBusy = haveGpu ? std::max(0.0f, stats.gpuMs - stats.gpuImageWaitMs) : -1.0f;
  float gpuImageWait = haveGpu ? stats.gpuImageWaitMs : -1.0f;

  WorldStats const &world = scene.world;
  CsvRow &row = frameRow;
  row.clear();
  row.add("frame", frameCount)
      .add("time_s", time)
      .add("frame_ms", timings.frameMs)
      .add("cpu_work_ms", cpuWork)
      .add("tick_ms", timings.tickMs)
      .add("update_ms", timings.updateMs)
      .add("mesh_ms", timings.meshMs)
      .add("stream_ms", timings.streamMs)
      .add("build_ms", timings.buildMs)
      .add("cull_ms", timings.cullMs)
      .add("shadow_fit_ms", timings.shadowFitMs)
      .add("entity_items_ms", timings.entityItemsMs)
      .add("gui_ms", timings.guiMs)
      .add("gui_begin_ms", timings.guiBeginMs)
      .add("system_report_ms", timings.systemReportMs)
      .add("log_ms", timings.logMs)
      .add("gui_overlay_ms", timings.overlayGuiMs)
      .add("gui_game_ms", timings.gameGuiMs)
      .add("gui_end_ms", timings.guiEndMs)
      .add("draw_commands_ms", stats.buildDrawsMs)
      .add("record_ms", stats.recordMs)
      .add("record_gui_ms", stats.overlayMs)
      .add("fence_wait_ms", stats.fenceWaitMs)
      .add("acquire_wait_ms", stats.acquireWaitMs)
      .add("present_ms", stats.presentMs)
      .add("gpu_ms", stats.gpuMs)
      .add("gpu_busy_ms", gpuBusy)
      .add("gpu_uploads_ms", stats.gpuUploadsMs)
      .add("gpu_cull_ms", stats.gpuCullMs)
      .add("gpu_shadow_ms", stats.gpuShadowMs)
      .add("gpu_mirror_ms", stats.gpuMirrorMs)
      .add("gpu_image_wait_ms", gpuImageWait)
      .add("gpu_scene_ms", stats.gpuSceneMs)
      .add("gpu_sky_ms", stats.gpuSkyMs)
      .add("gpu_far_ms", stats.gpuBackdropMs)
      .add("gpu_chunks_ms", stats.gpuChunksMs)
      .add("gpu_water_ms", stats.gpuWaterMs)
      .add("gpu_clouds_ms", stats.gpuCloudsMs)
      .add("gpu_gui_ms", stats.gpuOverlayMs)
      .add("gpu_upscale_ms", stats.gpuUpscaleMs)
      .add("gpu_idle_gap_ms", stats.gpuIdleGapMs)
      .add("draw_calls", asCount(stats.drawCalls))
      .add("meshes_drawn", asCount(stats.meshesDrawn))
      .add("draw_commands", asCount(stats.drawCommands))
      .add("triangles", asCount(stats.triangles))
      .add("shadow_meshes", asCount(stats.shadowMeshes))
      .add("shadow_draw_calls", asCount(stats.shadowDrawCalls))
      .add("shadow_triangles", asCount(stats.shadowTriangles))
      .add("rt_shadows", asCount(stats.tracedShadows ? 1u : 0u))
      .add("rt_instances", asCount(stats.rayTracing.instances))
      .add("rt_tlas", asCount(stats.rayTracing.topLevelAction))
      .add("rt_list", asCount(stats.rayTracing.listBuilt))
      .add("rt_built", asCount(stats.rayTracing.built))
      .add("rt_cpu_ms", stats.rayTracing.cpuMs)
      .add("rt_build_ms", stats.rayTracing.buildCpuMs)
      .add("rt_waiting", asCount(stats.rayTracing.waiting))
      .add("rt_cut", asCount(stats.rayTracing.cut))
      .add("rt_swapped", asCount(stats.rayTracing.swapped))
      .add("rt_dropped", asCount(stats.rayTracing.dropped))
      .add("rt_structures", asCount(stats.rayTracing.geometries))
      .add("rt_megabytes", static_cast<double>(stats.rayTracing.bytes) / 1.0e6)
      .add("mirror_passes", asCount(stats.mirrorPasses))
      .add("mirror_area", stats.mirrorArea)
      .add("mirror_triangles", asCount(stats.mirrorTriangles))
      .add("far_tiles", asCount(scene.farTerrain.tiles))
      .add("far_tiles_building", asCount(scene.farTerrain.building))
      .add("far_triangles", asCount(scene.farTerrain.triangles))
      .add("chunks_drawn", asCount(scene.chunksDrawn))
      .add("chunks_hidden", asCount(scene.chunksHidden))
      .add("chunks_occluded", asCount(scene.chunksOccluded))
      .add("search", asCount(scene.searchKind))
      .add("chunks_shadow_occluded", asCount(scene.chunksShadowOccluded))
      .add("chunks_loaded", asCount(world.chunks))
      .add("chunks_meshed", asCount(world.meshedChunks))
      .add("meshes_pending", asCount(world.pendingChunks))
      .add("meshes_in_flight", asCount(world.meshesInFlight))
      .add("columns_loaded", asCount(scene.streaming.loadedColumns))
      .add("columns_generating", asCount(scene.streaming.generatingColumns))
      .add("upload_queue_mb", static_cast<double>(scene.pool.queuedUploadBytes) / (1024.0 * 1024.0));
  if (frameCount == 0) {
    framesFile << row.header() << '\n';
  }
  framesFile << row.getLine() << '\n';
  if (frameCount % 60 == 59) {
    framesFile.flush(); // so that a crash still leaves what happened before it
  }

  if (records.size() < MAX_RECORDS) {
    records.push_back(FrameRecord{time, timings.frameMs, cpuWork, stats.fenceWaitMs, stats.acquireWaitMs,
                                  stats.presentMs, gpuBusy, gpuImageWait, stats.gpuIdleGapMs, timings.updateMs,
                                  timings.streamMs, timings.meshMs, timings.cullMs, timings.guiMs});
  } else {
    recordsFull = true;
  }
  ++frameCount;

  // What the second in progress adds up to.
  ++secondFrames;
  secondFrameMsSum += static_cast<double>(timings.frameMs);
  secondWorstMs = std::max(secondWorstMs, timings.frameMs);
  if (system.sequence != seenSequence) {
    seenSequence = system.sequence;
    for (ThreadPoolStats::Kind const &kind : system.pool.kinds) {
      std::string_view label = kind.label ? kind.label : "";
      if (label == "generate column") {
        generateLongestMs = std::max(generateLongestMs, 1000.0 * kind.longestSeconds);
      } else if (label == "mesh chunk") {
        meshLongestMs = std::max(meshLongestMs, 1000.0 * kind.longestSeconds);
      }
    }
  }
  if (std::chrono::duration<double>(now - secondStart).count() >= 1.0) {
    writeSecondRow(now, scene, system);
  }
}

void PerformanceLog::writeSecondRow(Clock::time_point now, SceneCounts const &scene, SystemReport const &system) {
  double wall = std::chrono::duration<double>(now - secondStart).count();

  // The main thread's share of a core (this runs on it).
  uint64_t mainCpu = currentThreadCpuNanoseconds();
  double mainCpuPercent = wall > 0.0 ? 100.0 * static_cast<double>(mainCpu - previousMainCpu) * 1e-9 / wall : 0.0;
  previousMainCpu = mainCpu;

  // The workers and their jobs, from the change since the previous row's report.
  double workersBusy = 0.0;
  double workersCore = 0.0;
  double generatePerSecond = 0.0;
  double generateAverageMs = 0.0;
  double meshPerSecond = 0.0;
  double meshAverageMs = 0.0;
  bool haveRates = false;
  double poolSeconds = std::chrono::duration<double>(system.sampledAt - previousSampledAt).count();
  if (havePrevious && poolSeconds > 0.25 && system.pool.workers.size() == previousPool.workers.size() &&
      !system.pool.workers.empty()) {
    haveRates = true;
    for (std::size_t i = 0; i < system.pool.workers.size(); ++i) {
      ThreadPoolStats::Worker const &latest = system.pool.workers[i];
      ThreadPoolStats::Worker const &before = previousPool.workers[i];
      workersBusy += std::clamp(100.0 * (latest.busySeconds - before.busySeconds) / poolSeconds, 0.0, 100.0);
      workersCore += std::clamp(100.0 * (latest.cpuSeconds - before.cpuSeconds) / poolSeconds, 0.0, 100.0);
    }
    workersBusy /= static_cast<double>(system.pool.workers.size());
    workersCore /= static_cast<double>(system.pool.workers.size());

    for (ThreadPoolStats::Kind const &kind : system.pool.kinds) {
      ThreadPoolStats::Kind before;
      for (ThreadPoolStats::Kind const &candidate : previousPool.kinds) {
        if (candidate.label == kind.label) {
          before = candidate;
        }
      }
      double finished = static_cast<double>(kind.finished - before.finished);
      double average = finished > 0.0 ? 1000.0 * (kind.totalSeconds - before.totalSeconds) / finished : 0.0;
      std::string_view label = kind.label ? kind.label : "";
      if (label == "generate column") {
        generatePerSecond = finished / poolSeconds;
        generateAverageMs = average;
      } else if (label == "mesh chunk") {
        meshPerSecond = finished / poolSeconds;
        meshAverageMs = average;
      }
    }
  }
  previousPool = system.pool;
  previousSampledAt = system.sampledAt;
  havePrevious = true;

  // The busiest threads of the program, as name#id:percent.
  std::string top;
  for (std::size_t i = 0; i < system.threads.size() && i < 5; ++i) {
    ThreadSample const &thread = system.threads[i];
    top += std::format("{}{}#{}:{:.0f}%", i > 0 ? " " : "", thread.name.empty() ? "unnamed" : thread.name, thread.id,
                       static_cast<double>(thread.cpuPercent));
  }

  WorldStats const &world = scene.world;
  CsvRow &row = secondRow;
  row.clear();
  row.add("time_s", std::chrono::duration<double>(now - startTime).count())
      .add("frames", secondFrames)
      .add("fps", wall > 0.0 ? static_cast<double>(secondFrames) / wall : 0.0, 1)
      .add("average_frame_ms", secondFrames > 0 ? secondFrameMsSum / static_cast<double>(secondFrames) : 0.0)
      .add("worst_frame_ms", static_cast<double>(secondWorstMs))
      .add("main_thread_cpu_percent", mainCpuPercent, 1)
      .add("program_cpu_percent", static_cast<double>(system.processCpuPercent), 1)
      .add("workers_busy_percent", workersBusy, 1)
      .add("workers_on_core_percent", workersCore, 1)
      .add("jobs_waiting_normal", asCount(system.pool.normalQueued))
      .add("jobs_waiting_background", asCount(system.pool.backgroundQueued))
      .add("generate_per_s", generatePerSecond, 1)
      .add("generate_average_ms", generateAverageMs, 2)
      .add("generate_longest_ms", generateLongestMs, 1)
      .add("mesh_per_s", meshPerSecond, 1)
      .add("mesh_average_ms", meshAverageMs, 2)
      .add("mesh_longest_ms", meshLongestMs, 1)
      .add("columns_loaded", asCount(scene.streaming.loadedColumns))
      .add("columns_generating", asCount(scene.streaming.generatingColumns))
      .add("chunks_loaded", asCount(world.chunks))
      .add("chunks_meshed", asCount(world.meshedChunks))
      .add("meshes_pending", asCount(world.pendingChunks))
      .add("streaming_budget_ms", static_cast<double>(system.streamingBudgetMs), 2)
      .add("present_mode", std::string(vk::to_string(system.presentMode)))
      .add("busiest_threads", top);
  if (secondRows == 0) {
    secondsFile << row.header() << '\n';
  }
  secondsFile << row.getLine() << '\n';
  secondsFile.flush();

  ++secondRows;
  mainCpuSum += mainCpuPercent;
  if (haveRates) {
    workerBusySum += workersBusy;
    workerCoreSum += workersCore;
    ++rowsWithRates;
  }

  secondStart = now;
  secondFrames = 0;
  secondFrameMsSum = 0.0;
  secondWorstMs = 0.0f;
  generateLongestMs = 0.0;
  meshLongestMs = 0.0;
}

void PerformanceLog::writeSummary() {
  std::ofstream out(prefix + "-summary.txt");
  if (!out) {
    return;
  }
  double seconds = std::chrono::duration<double>(stopTime - startTime).count();
  out << "Performance log\n===============\n\n" << context << "\n";
  out << std::format("Recorded {} frames in {:.1f} s: {:.1f} FPS on average.\n", frameCount, seconds,
                     seconds > 0.0 ? static_cast<double>(frameCount) / seconds : 0.0);
  if (recordsFull) {
    out << std::format("(The statistics below cover only the first {} frames.)\n", MAX_RECORDS);
  }
  if (records.empty()) {
    return;
  }

  auto average = [&](auto member, bool skipNegative = false) {
    double sum = 0.0;
    std::size_t n = 0;
    for (FrameRecord const &record : records) {
      double value = static_cast<double>(record.*member);
      if (skipNegative && value < 0.0) {
        continue;
      }
      sum += value;
      ++n;
    }
    return n > 0 ? sum / static_cast<double>(n) : 0.0;
  };

  std::vector<float> sorted;
  sorted.reserve(records.size());
  for (FrameRecord const &record : records) {
    sorted.push_back(record.frameMs);
  }
  std::ranges::sort(sorted);
  auto percentile = [&](double fraction) {
    return static_cast<double>(sorted[std::min(sorted.size() - 1, static_cast<std::size_t>(fraction * sorted.size()))]);
  };

  out << "\nFrame time (ms)\n---------------\n";
  out << std::format("average {:.2f}, median {:.2f}, 95th percentile {:.2f}, 99th percentile {:.2f}, worst {:.2f}\n",
                     average(&FrameRecord::frameMs), percentile(0.5), percentile(0.95), percentile(0.99),
                     static_cast<double>(sorted.back()));
  out << "Frames slower than:";
  for (double threshold : {16.7, 25.0, 33.4, 50.0, 100.0}) {
    auto slower = std::ranges::count_if(sorted, [threshold](float ms) { return static_cast<double>(ms) > threshold; });
    out << std::format("  {} ms: {} ({:.1f}%)", threshold, slower,
                       100.0 * static_cast<double>(slower) / static_cast<double>(sorted.size()));
  }
  out << "\n";

  double frame = average(&FrameRecord::frameMs);
  auto share = [&](double ms) { return frame > 0.0 ? 100.0 * ms / frame : 0.0; };
  double cpuWork = average(&FrameRecord::cpuWorkMs);
  double fence = average(&FrameRecord::fenceWaitMs);
  double acquire = average(&FrameRecord::acquireWaitMs);
  double present = average(&FrameRecord::presentMs);
  out << "\nWhere the average frame goes (CPU side, main thread)\n----------------------------------------------------\n";
  out << std::format("working {:.2f} ms ({:.0f}%), waiting for the GPU {:.2f} ms ({:.0f}%), waiting for an image "
                     "{:.2f} ms ({:.0f}%), submit + present {:.2f} ms ({:.0f}%)\n",
                     cpuWork, share(cpuWork), fence, share(fence), acquire, share(acquire), present, share(present));
  out << std::format("of the work: update {:.2f} ms (streaming {:.2f}, chunk meshing {:.2f}), culling {:.2f} ms, GUI "
                     "{:.2f} ms\n",
                     average(&FrameRecord::updateMs), average(&FrameRecord::streamMs), average(&FrameRecord::meshMs),
                     average(&FrameRecord::cullMs), average(&FrameRecord::guiMs));

  double gpuBusy = average(&FrameRecord::gpuBusyMs, true);
  double gpuImageWait = average(&FrameRecord::gpuImageWaitMs, true);
  double gpuIdleGap = average(&FrameRecord::gpuIdleGapMs, true);
  out << "\nGPU (its own clock)\n-------------------\n";
  out << std::format("busy {:.2f} ms ({:.0f}% of the frame), waiting for the swap chain image {:.2f} ms ({:.0f}%), "
                     "idle between frames {:.2f} ms ({:.0f}%)\n",
                     gpuBusy, share(gpuBusy), gpuImageWait, share(gpuImageWait), gpuIdleGap, share(gpuIdleGap));

  out << "\nThreads\n-------\n";
  if (secondRows > 0) {
    out << std::format("main thread used {:.0f}% of a core on average\n", mainCpuSum / static_cast<double>(secondRows));
  }
  if (rowsWithRates > 0) {
    out << std::format("worker threads: {:.0f}% of the time running jobs, {:.0f}% of the time on a core\n",
                       workerBusySum / static_cast<double>(rowsWithRates),
                       workerCoreSum / static_cast<double>(rowsWithRates));
    out << "(running well above on a core means the operating system keeps them waiting for one)\n";
  }

  // The slowest frames, and what each was doing.
  std::vector<std::size_t> order(records.size());
  std::iota(order.begin(), order.end(), std::size_t{0});
  std::size_t shown = std::min<std::size_t>(order.size(), 15);
  std::ranges::partial_sort(order, order.begin() + static_cast<std::ptrdiff_t>(shown),
                            [&](std::size_t a, std::size_t b) { return records[a].frameMs > records[b].frameMs; });
  out << "\nThe slowest frames (ms; -1 = not measured)\n------------------------------------------\n";
  out << "  time_s   frame    work   fence   image present gpu_busy gpu_img gpu_idle  update  stream    mesh    "
         "cull     gui\n";
  for (std::size_t i = 0; i < shown; ++i) {
    FrameRecord const &r = records[order[i]];
    out << std::format("{:8.2f} {:7.1f} {:7.1f} {:7.1f} {:7.1f} {:7.1f} {:8.1f} {:7.1f} {:8.1f} {:7.1f} {:7.1f} {:7.1f} "
                       "{:7.1f} {:7.1f}\n",
                       static_cast<double>(r.time), static_cast<double>(r.frameMs), static_cast<double>(r.cpuWorkMs),
                       static_cast<double>(r.fenceWaitMs), static_cast<double>(r.acquireWaitMs),
                       static_cast<double>(r.presentMs), static_cast<double>(r.gpuBusyMs),
                       static_cast<double>(r.gpuImageWaitMs), static_cast<double>(r.gpuIdleGapMs),
                       static_cast<double>(r.updateMs), static_cast<double>(r.streamMs), static_cast<double>(r.meshMs),
                       static_cast<double>(r.cullMs), static_cast<double>(r.guiMs));
  }
  out << "\nThe per-frame numbers are in the -frames.csv file, and the per-second thread numbers in -seconds.csv.\n";
}
