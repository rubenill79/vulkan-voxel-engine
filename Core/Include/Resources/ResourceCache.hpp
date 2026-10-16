#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Assert/Assert.hpp"
#include "Resources/AssetId.hpp"
#include "Resources/Handle.hpp"

namespace resources {

/**
 * @brief Where a resource is in its life.
 *
 * Loading is only ever seen from inside a loader today, since loads are synchronous; it is there so that
 * asynchronous loading (with the job system) does not change the API.
 */
enum class ResourceState : std::uint8_t {
  Loading, ///< The loader is running for the first time.
  Ready,   ///< There is data. If the last reload failed, error() says why and the data is the previous one.
  Failed,  ///< The first load failed (or hit a dependency cycle): there is no data, and error() says why.
};

template <typename T> class ResourceCache;

/**
 * @brief An owning reference to a resource in a ResourceCache<T>: the resource stays loaded while one exists.
 *
 * Copying counts one more user, destroying (or reset()) one less. Keep a Ref as long as the data is needed,
 * typically as a member of whatever uses it; take handle() to refer to the resource without owning it. An empty
 * Ref (default-constructed, moved from, or returned for a dependency cycle) behaves like a failed one: get() is
 * null. The cache must outlive every Ref to it, and a Ref is not thread-safe.
 */
template <typename T> class Ref {
public:
  Ref() = default;
  ~Ref() { reset(); }

  Ref(Ref const &other) noexcept : cache(other.cache), target(other.target) {
    if (cache != nullptr) {
      cache->retain(target);
    }
  }

  Ref(Ref &&other) noexcept
      : cache(std::exchange(other.cache, nullptr)), target(std::exchange(other.target, Handle<T>{})) {}

  Ref &operator=(Ref const &other) noexcept {
    Ref copy(other);
    swap(copy);
    return *this;
  }

  Ref &operator=(Ref &&other) noexcept {
    if (this != &other) {
      reset();
      cache = std::exchange(other.cache, nullptr);
      target = std::exchange(other.target, Handle<T>{});
    }
    return *this;
  }

  void swap(Ref &other) noexcept {
    std::swap(cache, other.cache);
    std::swap(target, other.target);
  }

  /**
   * @brief Let go of the resource (it stays cached until the cache's next collect()). Does nothing if empty.
   */
  void reset() noexcept {
    if (cache != nullptr) {
      ResourceCache<T> *const owner = std::exchange(cache, nullptr);
      owner->release(std::exchange(target, Handle<T>{}));
    }
  }

  /**
   * @brief The data, shared by every user of the resource and read-only.
   * @return Null while the resource has no data (loading, failed, empty). The address stays valid until the
   * resource is reloaded or freed, also while other resources are acquired, so check version() after a reload.
   */
  T const *get() const noexcept { return cache != nullptr ? cache->tryGet(target) : nullptr; }

  T const &operator*() const noexcept {
    ENGINE_ASSERT(get() != nullptr);
    return *get();
  }

  T const *operator->() const noexcept { return get(); }

  /**
   * @brief Check if this Ref refers to nothing.
   * @return True for a default-constructed or moved-from Ref. Says nothing about whether data is loaded: that
   * is state().
   */
  bool isEmpty() const noexcept { return cache == nullptr; }

  bool isReady() const noexcept { return state() == ResourceState::Ready; }

  ResourceState state() const noexcept {
    auto const *const slot = cache != nullptr ? cache->find(target) : nullptr;
    return slot != nullptr ? slot->state : ResourceState::Failed;
  }

  /**
   * @brief Why the last load or reload failed.
   * @return Empty when the last attempt succeeded.
   */
  std::string error() const {
    auto const *const slot = cache != nullptr ? cache->find(target) : nullptr;
    return slot != nullptr ? slot->error : std::string("empty reference");
  }

  /**
   * @brief How many times the data has been (re)loaded successfully: 0 until the first success, then 1, 2...
   * Compare with a stored value to find out that a hot reload replaced the data.
   */
  std::uint32_t version() const noexcept {
    auto const *const slot = cache != nullptr ? cache->find(target) : nullptr;
    return slot != nullptr ? slot->version : 0;
  }

  AssetId id() const noexcept {
    auto const *const slot = cache != nullptr ? cache->find(target) : nullptr;
    return slot != nullptr ? slot->id : AssetId{};
  }

  /**
   * @brief A non-owning handle to the resource: dead as soon as the last Ref to it is released.
   */
  Handle<T> handle() const noexcept { return target; }

private:
  friend class ResourceCache<T>;

  Ref(ResourceCache<T> *owner, Handle<T> reference) noexcept : cache(owner), target(reference) {}

  ResourceCache<T> *cache = nullptr;
  Handle<T> target;
};

/**
 * @brief Loads resources of one type once, shares them, counts their users and reloads them in place.
 *
 * This is the in-memory, CPU side of the asset system: the loader is a function you hand over (so a cache
 * needs no files, and tests need no disk), and what it returns is plain data. GPU objects are made from it by
 * a layer above. There is one cache per resource type, owned by whichever system needs that type, so the same
 * AssetId in two caches is two resources, and there is no global manager.
 *
 * acquire(id) returns a Ref: the first call loads, later ones share. When the last Ref to a resource goes, its
 * handles die at once, but the data stays cached and a later acquire(id) reuses it without loading; collect()
 * frees what nobody references, at a point of the frame the caller chooses. A failed load is cached too (a
 * missing file is not read again for every user): the Ref reports Failed with the error, and reload() retries.
 * reload(id) runs the loader again and, if it succeeds, replaces the data in place: Refs and handles stay valid
 * and version() goes up; if it fails, the previous data is kept, so a broken edit does not take down a running
 * game. Call it at a sync point of the frame, since the old data is destroyed. A loader may acquire other
 * resources (a material taking its textures) and keep the Refs in what it returns; a dependency cycle makes
 * every load on the cycle fail with an error instead of recursing.
 *
 * Not thread-safe (asynchronous loading comes with the job system). Data is shared and read-only. The cache
 * cannot be copied or moved, and must outlive every Ref to it; resources must not call back into their cache
 * from their destructors. A loader must not call collect(). A loader that throws is treated as a failed load.
 */
template <typename T> class ResourceCache {
  static_assert(std::is_object_v<T> && !std::is_const_v<T> && std::is_move_constructible_v<T>,
                "a resource type must be a movable, non-const object type");

public:
  using Loader = std::move_only_function<std::expected<T, std::string>(AssetId)>;

  /**
   * @param loaderFunction Called to load (or reload) a resource. Returns the data, or why it could not.
   */
  explicit ResourceCache(Loader loaderFunction) : loader(std::move(loaderFunction)) {}

  /**
   * Frees everything (cascading, so a resource that holds Refs to others of this cache goes too) and, in debug
   * builds, asserts that no Ref is left.
   */
  ~ResourceCache() {
    collect();
    ENGINE_ASSERT(totalRefs == 0, "a ResourceCache was destroyed while Refs to it were alive");
  }

  ResourceCache(ResourceCache const &) = delete;
  ResourceCache &operator=(ResourceCache const &) = delete;
  ResourceCache(ResourceCache &&) = delete;
  ResourceCache &operator=(ResourceCache &&) = delete;

  /**
   * @brief Get a resource, loading it if it is not cached.
   * @param id The asset.
   * @return A Ref to it, never null: if the load failed it reports Failed. Empty only when the asset is being
   * loaded right now further up the stack, which is a dependency cycle.
   */
  [[nodiscard]] Ref<T> acquire(AssetId id) {
    auto const found = byId.find(id);
    if (found != byId.end()) {
      std::uint32_t const index = found->second;
      if (slots[index].busy) {
        markCycle(index);
        return Ref<T>();
      }
      Slot &slot = slots[index];
      ++slot.refs;
      ++totalRefs;
      return Ref<T>(this, Handle<T>{index, slot.generation});
    }
    std::uint32_t const index = createSlot(id);
    try {
      load(index);
    } catch (...) {
      abandon(index);
      throw;
    }
    return Ref<T>(this, Handle<T>{index, slots[index].generation});
  }

  /**
   * @brief Run the loader again and replace the data in place.
   *
   * A resource nobody references is dropped instead (the next acquire loads it fresh). A resource that is being
   * loaded right now is left alone.
   * @param id The asset.
   * @return True if the loader ran and succeeded, so version() went up. False if it failed (the previous data,
   * if any, is kept), or there was nothing to reload.
   */
  bool reload(AssetId id) {
    auto const found = byId.find(id);
    if (found == byId.end()) {
      return false;
    }
    std::uint32_t const index = found->second;
    if (slots[index].busy) {
      return false;
    }
    if (slots[index].refs == 0) {
      freeSlot(index);
      return false;
    }
    return load(index);
  }

  /**
   * @brief Free every resource nobody references, and those only they referenced.
   * @return How many resources were freed.
   */
  std::size_t collect() {
    ENGINE_ASSERT(loadStack.empty(), "collect() called from inside a loader");
    if (!loadStack.empty()) {
      return 0;
    }
    std::size_t total = 0;
    for (std::size_t freed = sweep(); freed != 0; freed = sweep()) {
      total += freed;
    }
    return total;
  }

  /**
   * @brief The data behind a handle.
   * @return Null if the handle is null, dead (its last Ref was released, or it is from another cache) or the
   * resource has no data.
   */
  T const *tryGet(Handle<T> handle) const noexcept {
    Slot const *const slot = find(handle);
    return slot != nullptr ? slot->payload.get() : nullptr;
  }

  /**
   * @brief Check if a handle still refers to a resource somebody owns (it can still have no data if its load
   * failed).
   */
  bool isAlive(Handle<T> handle) const noexcept { return find(handle) != nullptr; }

  /**
   * @brief Check if a resource is cached (referenced or not, loaded or failed).
   */
  bool contains(AssetId id) const noexcept { return byId.contains(id); }

  /**
   * @brief Count the Refs to a resource.
   * @return 0 if it is not cached.
   */
  std::uint32_t useCount(AssetId id) const noexcept {
    auto const found = byId.find(id);
    return found != byId.end() ? slots[found->second].refs : 0;
  }

  /**
   * @brief Count the cached resources, referenced or not.
   */
  std::size_t size() const noexcept { return byId.size(); }

  /**
   * @brief Count the cached resources nobody references, which the next collect() frees.
   */
  std::size_t unreferencedCount() const noexcept {
    return static_cast<std::size_t>(
        std::count_if(slots.begin(), slots.end(), [](Slot const &slot) { return slot.used && slot.refs == 0; }));
  }

private:
  friend class Ref<T>;

  using Result = std::expected<std::unique_ptr<T>, std::string>;

  struct Slot {
    AssetId id;
    // Behind a pointer so that the address of the data survives the slot list growing.
    std::unique_ptr<T> payload;
    std::string error;
    std::uint32_t generation = 0;
    std::uint32_t refs = 0;
    std::uint32_t version = 0;
    ResourceState state = ResourceState::Loading;
    bool used = false;
    bool busy = false;  // its loader is running (first load or reload)
    bool cycle = false; // something asked for it while busy: its result is to be thrown away
  };

  /**
   * Marks a slot busy and on the stack of loads in progress for as long as the loader runs, also if it throws.
   */
  struct BusyScope {
    ResourceCache &cache;
    std::uint32_t index;

    BusyScope(ResourceCache &owner, std::uint32_t slotIndex) : cache(owner), index(slotIndex) {
      cache.loadStack.push_back(index);
      cache.slots[index].busy = true;
    }
    ~BusyScope() {
      cache.loadStack.pop_back();
      cache.slots[index].busy = false;
    }
    BusyScope(BusyScope const &) = delete;
    BusyScope &operator=(BusyScope const &) = delete;
  };

  Slot const *find(Handle<T> handle) const noexcept {
    if (handle.index >= slots.size()) {
      return nullptr; // also the null handle
    }
    Slot const &slot = slots[handle.index];
    return slot.used && slot.generation == handle.generation ? &slot : nullptr;
  }

  void retain(Handle<T> handle) noexcept {
    ENGINE_ASSERT(find(handle) != nullptr);
    ++slots[handle.index].refs;
    ++totalRefs;
  }

  /**
   * One Ref less. At zero the generation goes up, so every handle dies, but the data stays for a later acquire.
   */
  void release(Handle<T> handle) noexcept {
    ENGINE_ASSERT(find(handle) != nullptr && slots[handle.index].refs > 0);
    Slot &slot = slots[handle.index];
    --totalRefs;
    if (--slot.refs == 0) {
      ++slot.generation;
    }
  }

  /**
   * Take a slot for a new resource, already counting the Ref that acquire() is about to return.
   */
  std::uint32_t createSlot(AssetId id) {
    bool const reuse = !freeSlots.empty();
    ENGINE_ASSERT(reuse || slots.size() < Handle<T>::nullIndex);
    std::uint32_t const index = reuse ? freeSlots.back() : static_cast<std::uint32_t>(slots.size());
    if (!reuse) {
      // Room for every slot in the free list up front, so that freeing a slot never allocates.
      freeSlots.reserve(slots.size() + 1);
      slots.emplace_back();
    }
    try {
      byId.emplace(id, index);
    } catch (...) {
      if (!reuse) {
        slots.pop_back();
      }
      throw;
    }
    if (reuse) {
      freeSlots.pop_back();
    }
    Slot &slot = slots[index];
    slot.id = id;
    slot.state = ResourceState::Loading;
    slot.refs = 1;
    slot.version = 0;
    slot.used = true;
    ++totalRefs;
    return index;
  }

  /**
   * Undo createSlot() for a load that threw out of the cache's own bookkeeping.
   */
  void abandon(std::uint32_t index) noexcept {
    slots[index].refs = 0;
    --totalRefs;
    freeSlot(index);
  }

  /**
   * Destroy a slot's data and make the slot available again. Its generation is kept: it went up when the last
   * Ref was released, so no handle taken before can match the next resource that uses the slot.
   */
  void freeSlot(std::uint32_t index) noexcept {
    Slot &slot = slots[index];
    ENGINE_ASSERT(slot.refs == 0 && !slot.busy);
    byId.erase(slot.id);
    slot.used = false;
    slot.state = ResourceState::Loading;
    slot.version = 0;
    slot.error = std::string();
    freeSlots.push_back(index);
    std::unique_ptr<T> dying = std::move(slot.payload);
    // `dying` is destroyed here, after the slot is consistent: its destructor may release Refs to other
    // resources, which only counts them down.
  }

  std::size_t sweep() {
    std::size_t freed = 0;
    for (std::uint32_t index = 0; index < slots.size(); ++index) {
      if (slots[index].used && slots[index].refs == 0) {
        freeSlot(index);
        ++freed;
      }
    }
    return freed;
  }

  /**
   * Something asked for a resource whose loader is running: flag it and every load started under it, since
   * each of them is part of the cycle.
   */
  void markCycle(std::uint32_t index) {
    auto position = std::find(loadStack.begin(), loadStack.end(), index);
    ENGINE_ASSERT(position != loadStack.end());
    for (; position != loadStack.end(); ++position) {
      slots[*position].cycle = true;
    }
  }

  Result invokeLoader(AssetId id) {
    try {
      std::expected<T, std::string> loaded = loader(id);
      if (!loaded) {
        return std::unexpected(std::move(loaded.error()));
      }
      return std::make_unique<T>(std::move(*loaded));
    } catch (std::exception const &failure) {
      return std::unexpected(std::string("the loader threw: ") + failure.what());
    } catch (...) {
      return std::unexpected(std::string("the loader threw an exception"));
    }
  }

  /**
   * Run the loader for a slot and apply the result. The slot list can grow while the loader runs (it may
   * acquire other resources), so nothing of it is held across the call.
   * @return True if there is new data.
   */
  bool load(std::uint32_t index) {
    AssetId const id = slots[index].id;
    Result result = [&] {
      BusyScope const scope(*this, index);
      return invokeLoader(id);
    }();

    Slot &slot = slots[index];
    std::unique_ptr<T> discarded; // destroyed last, once the slot is consistent again
    if (slot.cycle) {
      slot.cycle = false;
      if (result) {
        discarded = std::move(*result);
      }
      result = std::unexpected("dependency cycle: asset " + std::to_string(id.value) +
                               " is needed while it is being loaded");
    }
    if (result) {
      discarded = std::move(slot.payload);
      slot.payload = std::move(*result);
      slot.state = ResourceState::Ready;
      slot.error.clear();
      ++slot.version;
      return true;
    }
    slot.error = std::move(result.error());
    if (slot.payload == nullptr) {
      slot.state = ResourceState::Failed;
    }
    return false;
  }

  Loader loader;
  std::vector<Slot> slots;
  std::vector<std::uint32_t> freeSlots;
  std::unordered_map<AssetId, std::uint32_t> byId;
  std::vector<std::uint32_t> loadStack;
  std::size_t totalRefs = 0;
};

} // namespace resources
