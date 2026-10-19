#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetRef.hpp"
#include "Events/EventBus.hpp"
#include "Events/Subscription.hpp"
#include "Resources/AssetId.hpp"
#include "Resources/ResourceCache.hpp"
#include "Serialization/Type.hpp"

namespace serialization {
class TypeRegistry;
}

namespace assets {

/**
 * @brief How the cooked bytes of an asset become the data of a resource: a function the owner of the resources hands over.
 * @param cooked What `AssetDatabase::read` gave. Valid for the call only (the data it makes must not point into it).
 * @param path The asset's virtual path, for the messages.
 * @return The data, or why the bytes are no good (it becomes the resource's `error()`).
 */
template <class T> using Decoder = std::function<std::expected<T, std::string>(std::span<std::byte const> cooked, std::string_view path)>;

namespace detail {

/** What `typedJsonDecoder<T>` does for any type: parse the cooked JSON and read it into `object`. Problems are one line each. */
std::expected<void, std::string> decodeTyped(serialization::TypeDesc const &type, void *object,
                                             std::span<std::byte const> cooked, std::string_view path,
                                             serialization::TypeRegistry const *registry);

/** Log lines of the channel `assets.resources`. */
void warnReloadFailed(std::string_view path, std::string_view why);
void warnRemoved(std::string_view path);

} // namespace detail

/**
 * @brief The decoder that goes with `TypedJsonImporter<T>`: the cooked form is compact JSON of a `T` with every field, so
 * reading it needs no defaults and no migrations (pass a registry only if `T`'s data may be of an older version anyway).
 * The cooked file is the program's own output, checked against its hash when it was read, so only the depth is limited.
 * A field the cooked JSON has and `T` has not is a warning on the log, anything else that does not read is an error.
 */
template <class T> Decoder<T> typedJsonDecoder(serialization::TypeRegistry const *registry = nullptr) {
  return [registry](std::span<std::byte const> cooked, std::string_view path) -> std::expected<T, std::string> {
    T object{};
    if (std::expected<void, std::string> const done = detail::decodeTyped(serialization::typeOf<T>(), &object, cooked, path, registry);
        !done) {
      return std::unexpected(done.error());
    }
    return object;
  };
}

/**
 * @brief The resources of one type, made from assets: a `resources::ResourceCache<T>` whose loader is
 * `AssetDatabase::read` plus a decoder, and that reloads in place when the database says an asset has a new cooked result.
 *
 * A system that owns data made from files (blocks, recipes, materials) makes one of these, acquires its resources by path
 * and keeps the `Ref`s. When the file is edited and the program does its frame (`rescan` and `apply` on the database,
 * `update`, the bus's `dispatch`), `Ref::version()` goes up and `Ref::get()` is the new data, with nothing else to do. At
 * `dispatch()` on the thread of the frame loop, which is where the cache may change, an `Updated` event of the database
 * has this effect:
 * - `Added`: a file appeared where there was no asset (a path acquired before its file was there, or a file deleted and
 *   made again): a resource held for that path is loaded now, which imports the asset at once on this thread.
 * - `Imported`: the resource is reloaded in place (unless the load that made it already saw this result: reading an asset
 *   that was not imported yet imports it and publishes the event too). The database says "a new result" when the source's
 *   bytes changed, so an edit that only adds a comment reloads the resource with equal data; a file saved again with the
 *   same bytes gives no event. If the new cooked bytes do not decode, the old data
 *   is kept, `Ref::error()` says why and the log has a warning, as for any failed reload.
 * - `Failed`: nothing. The database keeps its last good result and so does the cache; the reason is `AssetInfo::error` and
 *   on the log. A resource whose first load failed is loaded when the file is fixed.
 * - `Removed`: nothing but a warning. The data stays as long as someone holds it, and `collect()` frees it after that. If the
 *   file comes back, `Added` loads it again.
 *
 * Everything runs on the database's own thread (the cache is single-threaded and so is `AssetDatabase::read`). `acquire` of an
 * asset that is not imported yet imports it at once on the calling thread: `AssetDatabase::request` ahead of time makes it a
 * background job. Reloading a resource does not reload the ones built from it: a resource that holds other resources does not
 * learn that one of them changed (a material on its texture waits for phase 2).
 *
 * Every `Ref` must be gone before this object (the cache checks it), and the database and the bus must outlive it.
 */
template <class T> class AssetResources {
public:
  /**
   * @param database Where the cooked bytes come from.
   * @param bus Where the database's `Updated` events arrive: the bus the database was given.
   * @param decoder Turns cooked bytes into data (`typedJsonDecoder<T>()` for a `TypedJsonImporter<T>`).
   */
  AssetResources(AssetDatabase &database, events::EventBus &bus, Decoder<T> decoder)
      : database_(database), decoder_(std::move(decoder)), cache_([this](resources::AssetId id) { return load(id); }),
        subscription_(bus.subscribe<Updated>([this](Updated const &event) { onUpdated(event); })) {}

  AssetResources(AssetResources const &) = delete;
  AssetResources &operator=(AssetResources const &) = delete;

  /**
   * @brief The resource of the asset at a path, loaded now if it is not cached. Never null: a path with no asset, an import
   * that failed and bytes that do not decode give a `Ref` in the `Failed` state with the reason.
   */
  [[nodiscard]] resources::Ref<T> acquire(std::string_view path) { return cache_.acquire(idOf(path)); }

  /** @brief The same by id. */
  [[nodiscard]] resources::Ref<T> acquire(resources::AssetId id) { return cache_.acquire(id); }

  /** @brief The same by the reference a component holds; an empty one is a path with no asset, so a `Failed` resource. */
  [[nodiscard]] resources::Ref<T> acquire(AssetRef<T> const &reference) { return acquire(reference.path); }

  /** @brief Free what nobody holds. Call it where the frame can afford the destructors of the data. */
  std::size_t collect() { return cache_.collect(); }

  /** @brief The cache itself, for what it offers besides `acquire` (`useCount`, `size`, `contains`). */
  resources::ResourceCache<T> const &cache() const noexcept { return cache_; }

private:
  std::expected<T, std::string> load(resources::AssetId id) {
    std::optional<AssetInfo> known = database_.info(id);
    if (!known) {
      loadError_ = std::format("there is no asset with the id {:016x}", id.value);
      return std::unexpected(loadError_);
    }
    std::expected<Bytes, Error> const bytes = database_.read(known->path);
    if (!bytes) {
      loadError_ = bytes.error().message;
      return std::unexpected(loadError_);
    }
    known = database_.info(id); // reading may have imported it: this is the version of the bytes in hand
    std::expected<T, std::string> made = decoder_(std::span<std::byte const>(bytes->data(), bytes->size()), known->path);
    if (made) {
      loaded_[id.value] = known->version;
    } else {
      loadError_ = made.error();
    }
    return made;
  }

  void onUpdated(Updated const &event) {
    switch (event.kind) {
    case UpdateKind::Added:
      reloadCached(event, false);
      return;
    case UpdateKind::Imported:
      reloadCached(event, true);
      return;
    case UpdateKind::Failed:
      return;
    case UpdateKind::Removed:
      loaded_.erase(event.id.value); // a file that comes back starts counting versions again
      if (cache_.contains(event.id)) {
        detail::warnRemoved(event.path);
      }
      return;
    }
  }

  /** Reload the resource of an asset if one is cached, unless (for a new result) the load that made it saw that one already. */
  void reloadCached(Updated const &event, bool skipSeen) {
    // An asset with no resource is not cached: `reload` has nothing to do for it and `useCount` is 0.
    auto const seen = loaded_.find(event.id.value);
    if (skipSeen && seen != loaded_.end() && event.version <= seen->second) {
      return;
    }
    bool const held = cache_.useCount(event.id) > 0;
    if (!cache_.reload(event.id) && held) {
      detail::warnReloadFailed(event.path, loadError_);
    }
  }

  AssetDatabase &database_;
  Decoder<T> decoder_;
  // The version of the database's cooked result that each resource was made from: one entry for each asset ever acquired
  // (bounded by the number of assets), forgotten when its file goes.
  std::unordered_map<std::uint64_t, std::uint32_t> loaded_;
  std::string loadError_;
  resources::ResourceCache<T> cache_;
  // Last, so that it is destroyed first: nothing calls into the cache while it goes.
  events::Subscription subscription_;
};

} // namespace assets
