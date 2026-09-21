#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "Engine/DebugOverlay.hpp"

/**
 * @brief Records how the frames went to files that can be read afterwards (by a person, or by anything that reads
 * text), instead of only showing them on screen.
 *
 * Three files are written into a directory, named after the time recording started:
 *  - `perf-<time>-frames.csv`: one line per frame, with the CPU and GPU timings and the world's counters. The
 *    renderer's numbers describe the frame before (the GPU's, a couple of frames before), since that is when they
 *    are known.
 *  - `perf-<time>-seconds.csv`: one line per second, with what the threads were doing (the main thread's and the
 *    workers' processor use, job rates and times, the busiest threads of the program).
 *  - `perf-<time>-summary.txt`: written when recording stops: the averages, the slowest frames and what each of
 *    them was doing, and the setup (machine, present mode, view distance) so that the numbers can be read in context.
 *
 * Everything is on the main thread. Recording costs about a line of text per frame. (Started with F2, or the button in
 * the performance window; not F12, which on Windows is the debugger's key.)
 */
class PerformanceLog {
public:
  ~PerformanceLog();

  /**
   * @brief Start recording.
   * @param directory Where to put the files (created if needed).
   * @param context Lines describing the setup, copied into the summary.
   * @return False if the files couldn't be created.
   */
  bool start(std::filesystem::path const &directory, std::string const &context);

  /**
   * @brief Stop recording: close the files and write the summary. Does nothing if not recording.
   */
  void stop();

  /**
   * @brief Get whether frames are being recorded.
   * @return True while recording.
   */
  bool isRecording() const { return recording; }

  /**
   * @brief Add a frame to the log (does nothing unless recording). Call it once a frame.
   * @param timings The engine's CPU-side timings for this frame.
   * @param stats What the renderer measured about the previous frames.
   * @param scene What the world contributed to the frame.
   * @param system What the engine knows about threads and the display.
   */
  void recordFrame(FrameTimings const &timings, RenderStats const &stats, SceneCounts const &scene,
                   SystemReport const &system);

  /**
   * @brief Get how many frames have been recorded.
   * @return The number of frames.
   */
  uint64_t getFrameCount() const { return frameCount; }

  /**
   * @brief Get how long recording has been going.
   * @return The time in seconds, or how long it went if it has stopped.
   */
  double getSeconds() const;

  /**
   * @brief Get where the log is (the path of the frames file, or of the last one if not recording).
   * @return The path, empty if nothing was ever recorded.
   */
  std::string const &getPath() const { return framesPath; }

private:
  using Clock = std::chrono::steady_clock;

  // One line of a CSV file, with the column names beside the values so that the header can't get out of step. The
  // values are written straight into one string and the names are string literals, so once the buffers have grown a
  // row allocates nothing: this runs every frame, and allocating is one of the slow things a program can do while
  // other threads are doing it too.
  class CsvRow {
  public:
    void clear() {
      names.clear();
      line.clear();
    }
    CsvRow &add(char const *name, double value, int decimals = 3);
    CsvRow &add(char const *name, uint64_t value);
    CsvRow &add(char const *name, std::string_view text);
    std::string header() const;
    std::string const &getLine() const { return line; }

  private:
    std::vector<char const *> names;
    std::string line;
  };

  // The numbers kept for every frame to work out the summary.
  struct FrameRecord {
    float time;
    float frameMs;
    float cpuWorkMs;
    float fenceWaitMs;
    float acquireWaitMs;
    float presentMs;
    float gpuBusyMs;
    float gpuImageWaitMs;
    float gpuIdleGapMs;
    float updateMs;
    float streamMs;
    float meshMs;
    float cullMs;
    float guiMs;
  };

  bool recording = false;
  CsvRow frameRow;
  CsvRow secondRow;
  std::string context;
  std::string prefix;
  std::string framesPath;
  std::ofstream framesFile;
  std::ofstream secondsFile;
  Clock::time_point startTime;
  Clock::time_point stopTime;
  uint64_t frameCount = 0;
  uint64_t secondRows = 0;
  std::vector<FrameRecord> records;
  bool recordsFull = false;

  // The second being counted.
  Clock::time_point secondStart;
  uint64_t secondFrames = 0;
  double secondFrameMsSum = 0.0;
  float secondWorstMs = 0.0f;

  // What the previous second's row was worked out from.
  bool havePrevious = false;
  ThreadPoolStats previousPool;
  Clock::time_point previousSampledAt;
  uint64_t previousMainCpu = 0;
  uint64_t seenSequence = 0;
  double generateLongestMs = 0.0; // the longest job seen since the last row, of the two kinds the row reports
  double meshLongestMs = 0.0;

  // Totals of what the workers did over the whole recording, for the summary.
  double workerBusySum = 0.0;
  double workerCoreSum = 0.0;
  double mainCpuSum = 0.0;
  uint64_t rowsWithRates = 0;

  void writeSecondRow(Clock::time_point now, SceneCounts const &scene, SystemReport const &system);
  void writeSummary();
};
