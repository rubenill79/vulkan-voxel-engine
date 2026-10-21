#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

/**
 * @file
 * The retirement of GPU resources (Docs/adr/009-graphics-foundation.md, section D; the "per-frame generations" that
 * `Docs/adr/004-memory.md` left for phase 2). A resource that a frame in flight may still read must not be destroyed when the
 * last owner lets go of it: it is *retired*, and freed once the GPU has finished the frame it was last recorded in.
 */
namespace rhi {

/**
 * @brief A list of things to free once a frame has completed.
 *
 * `retire` may be called from any thread and takes no lock (one compare-and-swap on a stack of nodes); `collect` and `drain` are
 * for the thread that runs the frame loop. A retired thing is stamped with the frame in progress (`beginFrame`) and freed when
 * `collect` is told that frame has completed on the GPU. **Call `retire` only after the last command that uses the resource has
 * been recorded**: a thread that recorded in frame N has seen `beginFrame(N)`, so its stamp is N or later, and N is safe.
 *
 * Things are freed oldest-retired first. A deleter that retires something else is fine (it waits for a later `collect`); one
 * that calls `collect` or `drain` deadlocks.
 */
class Retirer {
public:
  /** @brief What frees the thing: the object it owns, or a call to the allocator's destroy function. It must not throw. */
  using Deleter = std::move_only_function<void() noexcept>;

  struct Counters {
    /** Things retired since the start. */
    std::uint64_t retired = 0;
    /** Things freed. */
    std::uint64_t freed = 0;
    /** Retired and not freed yet. */
    std::uint64_t pending = 0;
  };

  Retirer() = default;
  /** @brief Frees what is left. The GPU must be idle by then (the device waits before it destroys this). */
  ~Retirer();

  Retirer(Retirer const &) = delete;
  Retirer &operator=(Retirer const &) = delete;

  /** @brief The frame that is being recorded from now on: what is retired next is stamped with it. Frames only go up. */
  void beginFrame(std::uint64_t frame) noexcept { frame_.store(frame, std::memory_order_release); }

  /** @brief The frame in progress, 0 before the first. */
  std::uint64_t frame() const noexcept { return frame_.load(std::memory_order_acquire); }

  /** @brief Free `deleter`'s thing once the frame in progress has completed. Any thread. */
  void retire(Deleter deleter);

  /** @brief Keep `object` alive until then and destroy it: the way to retire a `vk::raii` handle or a smart pointer. */
  template <class T> void retireObject(T object) {
    retire([held = std::move(object)]() mutable noexcept { (void)held; });
  }

  /**
   * @brief Free everything stamped with a frame up to `completed`, the frame loop's timeline value.
   * @return How many things were freed.
   */
  std::size_t collect(std::uint64_t completed);

  /** @brief Free everything, whatever its frame. Only when the GPU is idle. */
  std::size_t drain() { return collect(~std::uint64_t{0}); }

  Counters counters() const noexcept;

private:
  struct Node {
    Node *next = nullptr;
    std::uint64_t stamp = 0;
    Deleter deleter;
  };

  std::atomic<std::uint64_t> frame_{0};
  std::atomic<Node *> head_{nullptr};
  std::atomic<std::uint64_t> retired_{0};
  std::atomic<std::uint64_t> freed_{0};

  // Only the collecting thread touches these; the mutex keeps a second collector from corrupting them.
  std::mutex collectMutex_;
  std::vector<Node *> pending_;
};

} // namespace rhi
