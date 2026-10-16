#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "Resources/ResourceCache.hpp"

namespace {

using resources::AssetId;
using resources::Handle;
using resources::Ref;
using resources::ResourceCache;
using resources::ResourceState;

// Move-only, and counts how many instances are alive: a cache that leaks, double-destroys or keeps data it
// should have freed shows up as a wrong count.
struct Blob {
  static inline int live = 0;

  std::string text;

  explicit Blob(std::string value) : text(std::move(value)) { ++live; }
  Blob(Blob &&other) noexcept : text(std::move(other.text)) { ++live; }
  Blob(Blob const &) = delete;
  Blob &operator=(Blob const &) = delete;
  Blob &operator=(Blob &&) = delete;
  ~Blob() { --live; }
};

using BlobCache = ResourceCache<Blob>;

// A fake file system: files[id] is the text of the file, no entry means the file is missing. Every call of
// the loader is recorded.
struct Source {
  std::map<std::uint64_t, std::string> files;
  std::vector<std::uint64_t> loads;

  BlobCache::Loader loader() {
    return [this](AssetId id) -> std::expected<Blob, std::string> {
      loads.push_back(id.value);
      auto const found = files.find(id.value);
      if (found == files.end()) {
        return std::unexpected("missing file " + std::to_string(id.value));
      }
      return Blob(found->second);
    };
  }

  std::size_t loadsOf(std::uint64_t id) const {
    std::size_t count = 0;
    for (std::uint64_t loaded : loads) {
      count += loaded == id ? 1 : 0;
    }
    return count;
  }
};

// A resource that refers to another resource of its own type: dependencies inside one cache.
struct Node {
  static inline int live = 0;

  Ref<Node> child;
  int depth;

  Node(Ref<Node> next, int level) : child(std::move(next)), depth(level) { ++live; }
  Node(Node &&other) noexcept : child(std::move(other.child)), depth(other.depth) { ++live; }
  Node(Node const &) = delete;
  Node &operator=(Node const &) = delete;
  Node &operator=(Node &&) = delete;
  ~Node() { --live; }
};

struct Number {
  int value;
};

// A resource that refers to a resource of another cache.
struct Material {
  Ref<Blob> texture;
};

bool mentions(std::string const &text, char const *part) { return text.find(part) != std::string::npos; }

} // namespace

TEST_CASE("acquire_loads_once_and_shares_the_data") {
  Source source;
  source.files[1] = "one";
  {
    BlobCache cache(source.loader());
    Ref<Blob> first = cache.acquire(AssetId{1});
    Ref<Blob> second = cache.acquire(AssetId{1});

    CHECK(source.loads.size() == 1);
    CHECK(first.isReady());
    CHECK(first.get() != nullptr);
    CHECK(first.get() == second.get());
    CHECK(first.get()->text == "one");
    CHECK((*first).text == "one");
    CHECK(first->text == "one");
    CHECK(first.handle() == second.handle());
    CHECK(first.id() == AssetId{1});
    CHECK(first.version() == 1);
    CHECK(first.error().empty());
    CHECK(cache.useCount(AssetId{1}) == 2);
    CHECK(cache.size() == 1);
    CHECK(Blob::live == 1);
  }
  CHECK(Blob::live == 0);
}

TEST_CASE("different_ids_are_different_resources") {
  Source source;
  source.files[1] = "one";
  source.files[2] = "two";
  BlobCache cache(source.loader());

  Ref<Blob> one = cache.acquire(AssetId{1});
  Ref<Blob> two = cache.acquire(AssetId{2});

  CHECK(source.loads.size() == 2);
  CHECK(one.get() != two.get());
  CHECK(one.handle() != two.handle());
  CHECK(one.get()->text == "one");
  CHECK(two.get()->text == "two");
  CHECK(cache.size() == 2);
}

TEST_CASE("the_same_id_in_caches_of_different_types_is_two_resources") {
  Source source;
  source.files[1] = "one";
  BlobCache blobs(source.loader());
  ResourceCache<Number> numbers([](AssetId id) -> std::expected<Number, std::string> {
    return Number{static_cast<int>(id.value) * 10};
  });

  Ref<Blob> blob = blobs.acquire(AssetId{1});
  Ref<Number> number = numbers.acquire(AssetId{1});
  CHECK(blob.get()->text == "one");
  CHECK(number.get()->value == 10);

  blob.reset();
  CHECK(blobs.collect() == 1);
  CHECK(blobs.size() == 0);
  CHECK(numbers.size() == 1);
  CHECK(number.get()->value == 10);
}

TEST_CASE("the_last_release_keeps_the_data_cached") {
  Source source;
  source.files[1] = "one";
  BlobCache cache(source.loader());

  Ref<Blob> first = cache.acquire(AssetId{1});
  Blob const *const address = first.get();
  first.reset();
  CHECK(cache.useCount(AssetId{1}) == 0);
  CHECK(cache.contains(AssetId{1}));
  CHECK(cache.unreferencedCount() == 1);
  CHECK(Blob::live == 1);

  Ref<Blob> again = cache.acquire(AssetId{1});
  CHECK(source.loads.size() == 1);
  CHECK(again.get() == address);
  CHECK(again.isReady());
  CHECK(cache.unreferencedCount() == 0);
}

TEST_CASE("releasing_the_last_ref_kills_every_older_handle_at_once") {
  Source source;
  source.files[1] = "one";
  BlobCache cache(source.loader());

  Ref<Blob> first = cache.acquire(AssetId{1});
  Handle<Blob> const handle = first.handle();
  CHECK(cache.isAlive(handle));
  CHECK(cache.tryGet(handle) == first.get());

  Ref<Blob> copy = first;
  first.reset();
  CHECK(cache.isAlive(handle)); // one Ref is left

  copy.reset();
  CHECK(!cache.isAlive(handle)); // before any collect(), although the data is still cached
  CHECK(cache.tryGet(handle) == nullptr);
  CHECK(cache.contains(AssetId{1}));

  Ref<Blob> again = cache.acquire(AssetId{1});
  CHECK(again.handle().index == handle.index);
  CHECK(again.handle() != handle);
  CHECK(cache.tryGet(handle) == nullptr);
  CHECK(cache.tryGet(again.handle()) == again.get());
}

TEST_CASE("collect_frees_only_what_nobody_references") {
  Source source;
  source.files[1] = "one";
  source.files[2] = "two";
  source.files[3] = "three";
  BlobCache cache(source.loader());

  Ref<Blob> kept = cache.acquire(AssetId{1});
  {
    Ref<Blob> second = cache.acquire(AssetId{2});
    Ref<Blob> third = cache.acquire(AssetId{3});
  }
  CHECK(cache.unreferencedCount() == 2);

  CHECK(cache.collect() == 2);
  CHECK(cache.size() == 1);
  CHECK(cache.contains(AssetId{1}));
  CHECK(!cache.contains(AssetId{2}));
  CHECK(Blob::live == 1);
  CHECK(kept.get()->text == "one");
  CHECK(cache.collect() == 0);

  Ref<Blob> second = cache.acquire(AssetId{2});
  CHECK(source.loadsOf(2) == 2); // freed, so it had to be loaded again
  CHECK(second.get()->text == "two");
}

TEST_CASE("a_freed_slot_is_reused_and_the_old_handles_stay_dead") {
  Source source;
  source.files[1] = "one";
  source.files[2] = "two";
  BlobCache cache(source.loader());

  Handle<Blob> old;
  {
    Ref<Blob> first = cache.acquire(AssetId{1});
    old = first.handle();
  }
  CHECK(cache.collect() == 1);

  Ref<Blob> second = cache.acquire(AssetId{2});
  CHECK(second.handle().index == old.index); // the slot was reused
  CHECK(second.handle().generation != old.generation);
  CHECK(!cache.isAlive(old));
  CHECK(cache.tryGet(old) == nullptr);

  CHECK(!cache.isAlive(Handle<Blob>{}));
  CHECK(!cache.isAlive(Handle<Blob>{999, 0}));
}

TEST_CASE("handles_compare_and_hash") {
  Source source;
  source.files[1] = "one";
  source.files[2] = "two";
  BlobCache cache(source.loader());
  Ref<Blob> one = cache.acquire(AssetId{1});
  Ref<Blob> two = cache.acquire(AssetId{2});

  std::unordered_set<Handle<Blob>> set;
  set.insert(one.handle());
  set.insert(two.handle());
  set.insert(one.handle());
  CHECK(set.size() == 2);
  CHECK(set.contains(two.handle()));
  CHECK(Handle<Blob>::null().isNull());
  CHECK(!one.handle().isNull());

  std::unordered_set<AssetId> ids{AssetId{1}, AssetId{2}, AssetId{1}};
  CHECK(ids.size() == 2);
}

TEST_CASE("ref_copies_moves_and_assignments_keep_the_counts") {
  Source source;
  source.files[1] = "one";
  source.files[2] = "two";
  BlobCache cache(source.loader());

  Ref<Blob> first = cache.acquire(AssetId{1});
  CHECK(cache.useCount(AssetId{1}) == 1);

  Ref<Blob> copy = first;
  CHECK(cache.useCount(AssetId{1}) == 2);

  Ref<Blob> moved = std::move(first);
  CHECK(cache.useCount(AssetId{1}) == 2);
  CHECK(first.isEmpty());
  CHECK(first.get() == nullptr);
  CHECK(!moved.isEmpty());

  copy = cache.acquire(AssetId{2}); // assigning over a Ref lets go of what it held
  CHECK(cache.useCount(AssetId{1}) == 1);
  CHECK(cache.useCount(AssetId{2}) == 1);

  Ref<Blob> &alias = moved;
  moved = alias; // self assignment
  CHECK(cache.useCount(AssetId{1}) == 1);
  moved = std::move(alias);
  CHECK(cache.useCount(AssetId{1}) == 1);
  CHECK(moved.get() != nullptr);

  moved.reset();
  moved.reset();
  CHECK(cache.useCount(AssetId{1}) == 0);
}

TEST_CASE("an_empty_ref_behaves_like_a_failed_one") {
  Ref<Blob> empty;
  CHECK(empty.isEmpty());
  CHECK(empty.get() == nullptr);
  CHECK(empty.state() == ResourceState::Failed);
  CHECK(!empty.isReady());
  CHECK(empty.version() == 0);
  CHECK(empty.handle().isNull());
  CHECK(empty.error() == "empty reference");
  empty.reset();

  Ref<Blob> copy = empty;
  CHECK(copy.isEmpty());
}

TEST_CASE("a_failed_load_is_cached_and_reported") {
  Source source;
  BlobCache cache(source.loader());

  Ref<Blob> first = cache.acquire(AssetId{7});
  CHECK(first.state() == ResourceState::Failed);
  CHECK(!first.isReady());
  CHECK(first.get() == nullptr);
  CHECK(mentions(first.error(), "missing file 7"));
  CHECK(first.version() == 0);
  CHECK(cache.isAlive(first.handle()));
  CHECK(cache.tryGet(first.handle()) == nullptr);

  Ref<Blob> second = cache.acquire(AssetId{7});
  CHECK(source.loads.size() == 1); // not asked for again
  CHECK(second.state() == ResourceState::Failed);
  CHECK(cache.useCount(AssetId{7}) == 2);
}

TEST_CASE("reload_retries_a_failed_load") {
  Source source;
  BlobCache cache(source.loader());
  Ref<Blob> ref = cache.acquire(AssetId{7});
  Handle<Blob> const handle = ref.handle();
  CHECK(ref.state() == ResourceState::Failed);

  source.files[7] = "seven";
  CHECK(cache.reload(AssetId{7}));

  CHECK(source.loads.size() == 2);
  CHECK(ref.state() == ResourceState::Ready);
  CHECK(ref.get() != nullptr);
  CHECK(ref.get()->text == "seven");
  CHECK(ref.version() == 1);
  CHECK(ref.error().empty());
  CHECK(ref.handle() == handle);
  CHECK(cache.isAlive(handle));
}

TEST_CASE("reload_replaces_the_data_in_place") {
  Source source;
  source.files[1] = "old";
  BlobCache cache(source.loader());
  Ref<Blob> ref = cache.acquire(AssetId{1});
  Ref<Blob> other = cache.acquire(AssetId{1});
  Handle<Blob> const handle = ref.handle();
  CHECK(ref.version() == 1);

  source.files[1] = "new";
  CHECK(cache.reload(AssetId{1}));

  CHECK(ref.get()->text == "new");
  CHECK(other.get()->text == "new");
  CHECK(ref.get() == other.get());
  CHECK(ref.version() == 2);
  CHECK(ref.handle() == handle);
  CHECK(cache.isAlive(handle));
  CHECK(cache.tryGet(handle) == ref.get());
  CHECK(cache.useCount(AssetId{1}) == 2);
  CHECK(Blob::live == 1); // the old data is gone
}

TEST_CASE("a_failed_reload_keeps_the_old_data") {
  Source source;
  source.files[1] = "good";
  BlobCache cache(source.loader());
  Ref<Blob> ref = cache.acquire(AssetId{1});

  source.files.erase(1);
  CHECK(!cache.reload(AssetId{1}));

  CHECK(ref.state() == ResourceState::Ready);
  CHECK(ref.get() != nullptr);
  CHECK(ref.get()->text == "good");
  CHECK(ref.version() == 1);
  CHECK(mentions(ref.error(), "missing file 1"));
  CHECK(Blob::live == 1);

  source.files[1] = "fixed";
  CHECK(cache.reload(AssetId{1}));
  CHECK(ref.get()->text == "fixed");
  CHECK(ref.version() == 2);
  CHECK(ref.error().empty());
}

TEST_CASE("reload_drops_a_resource_nobody_references") {
  Source source;
  source.files[1] = "one";
  BlobCache cache(source.loader());

  CHECK(!cache.reload(AssetId{1})); // nothing cached yet
  CHECK(source.loads.empty());

  {
    Ref<Blob> ref = cache.acquire(AssetId{1});
  }
  CHECK(!cache.reload(AssetId{1}));
  CHECK(!cache.contains(AssetId{1}));
  CHECK(Blob::live == 0);
  CHECK(source.loads.size() == 1); // dropped, not loaded again

  Ref<Blob> again = cache.acquire(AssetId{1});
  CHECK(source.loads.size() == 2);
}

TEST_CASE("a_loader_can_acquire_other_resources_while_the_cache_grows") {
  ResourceCache<Node> *self = nullptr;
  ResourceCache<Node> nodes([&self](AssetId id) -> std::expected<Node, std::string> {
    Ref<Node> child;
    if (id.value < 40) {
      child = self->acquire(AssetId{id.value + 1}); // grows the slot list while this loader runs
    }
    return Node(std::move(child), static_cast<int>(id.value));
  });
  self = &nodes;

  Ref<Node> leaf = nodes.acquire(AssetId{40});
  Node const *const leafAddress = leaf.get();

  Ref<Node> root = nodes.acquire(AssetId{1});
  CHECK(root.isReady());
  CHECK(nodes.size() == 40);
  CHECK(leaf.get() == leafAddress); // the data does not move when the slot list grows
  CHECK(leaf.get()->depth == 40);

  int length = 0;
  for (Node const *node = root.get(); node != nullptr; node = node->child.get()) {
    CHECK(node->depth == length + 1);
    ++length;
  }
  CHECK(length == 40);
  CHECK(nodes.useCount(AssetId{40}) == 2); // the test's Ref and node 39's child
}

TEST_CASE("collect_frees_dependencies_that_only_the_freed_resources_held") {
  ResourceCache<Node> *self = nullptr;
  ResourceCache<Node> nodes([&self](AssetId id) -> std::expected<Node, std::string> {
    Ref<Node> child;
    if (id.value < 40) {
      child = self->acquire(AssetId{id.value + 1});
    }
    return Node(std::move(child), static_cast<int>(id.value));
  });
  self = &nodes;

  {
    // Node 2 first, so that its chain sits in the low slots and node 1, which refers to it, in a high one:
    // one pass over the slots frees node 1 only, and the rest needs the passes that follow.
    Ref<Node> inner = nodes.acquire(AssetId{2});
    Ref<Node> outer = nodes.acquire(AssetId{1});
    CHECK(nodes.size() == 40);
  }
  CHECK(nodes.unreferencedCount() == 1); // node 1: the others are held by the one before them

  CHECK(nodes.collect() == 40);
  CHECK(nodes.size() == 0);
  CHECK(Node::live == 0);
}

TEST_CASE("a_dependency_in_another_cache_is_released_with_its_owner") {
  Source source;
  source.files[1] = "texture";
  BlobCache blobs(source.loader());
  ResourceCache<Material> materials([&blobs](AssetId id) -> std::expected<Material, std::string> {
    Ref<Blob> texture = blobs.acquire(id);
    if (!texture.isReady()) {
      return std::unexpected("no texture for " + std::to_string(id.value));
    }
    return Material{std::move(texture)};
  });

  Ref<Material> material = materials.acquire(AssetId{1});
  CHECK(material.isReady());
  CHECK(material.get()->texture.get()->text == "texture");
  CHECK(blobs.useCount(AssetId{1}) == 1);

  material.reset();
  CHECK(blobs.useCount(AssetId{1}) == 1); // the cached material still holds its texture
  CHECK(materials.collect() == 1);
  CHECK(blobs.useCount(AssetId{1}) == 0);
  CHECK(blobs.collect() == 1);

  Ref<Material> missing = materials.acquire(AssetId{2});
  CHECK(missing.state() == ResourceState::Failed);
  CHECK(mentions(missing.error(), "no texture for 2"));
  CHECK(blobs.useCount(AssetId{2}) == 0); // the loader's Ref went with its failure
}

TEST_CASE("a_dependency_cycle_fails_instead_of_recursing") {
  std::vector<std::uint64_t> loads;
  ResourceCache<Node> *self = nullptr;
  ResourceCache<Node> nodes([&](AssetId id) -> std::expected<Node, std::string> {
    loads.push_back(id.value);
    // 1 needs 2, 2 needs 1, and 3 needs itself
    std::uint64_t const next = id.value == 1 ? 2 : id.value == 2 ? 1 : 3;
    Ref<Node> child = self->acquire(AssetId{next});
    return Node(std::move(child), static_cast<int>(id.value));
  });
  self = &nodes;

  Ref<Node> one = nodes.acquire(AssetId{1});
  CHECK(one.state() == ResourceState::Failed);
  CHECK(mentions(one.error(), "dependency cycle"));
  CHECK((loads == std::vector<std::uint64_t>{1, 2}));

  Ref<Node> two = nodes.acquire(AssetId{2}); // the other end of the cycle failed too, and is cached as such
  CHECK(two.state() == ResourceState::Failed);
  CHECK(mentions(two.error(), "dependency cycle"));
  CHECK(loads.size() == 2);
  CHECK(nodes.useCount(AssetId{2}) == 1); // only this Ref: what the loader of 1 built was thrown away
  CHECK(Node::live == 0);

  Ref<Node> three = nodes.acquire(AssetId{3});
  CHECK(three.state() == ResourceState::Failed);
  CHECK(mentions(three.error(), "dependency cycle"));
  CHECK(Node::live == 0);

  one.reset();
  two.reset();
  three.reset();
  CHECK(nodes.collect() == 3);
  CHECK(nodes.size() == 0);
}

TEST_CASE("reloading_a_resource_from_its_own_loader_does_nothing") {
  ResourceCache<Number> *self = nullptr;
  int loads = 0;
  bool reloaded = true;
  ResourceCache<Number> numbers([&](AssetId id) -> std::expected<Number, std::string> {
    ++loads;
    reloaded = self->reload(id);
    return Number{1};
  });
  self = &numbers;

  Ref<Number> number = numbers.acquire(AssetId{1});
  CHECK(number.isReady());
  CHECK(!reloaded);
  CHECK(loads == 1);
}

TEST_CASE("a_throwing_loader_is_a_failed_load") {
  ResourceCache<Number> numbers([](AssetId id) -> std::expected<Number, std::string> {
    if (id.value == 1) {
      throw std::runtime_error("boom");
    }
    if (id.value == 2) {
      throw 42;
    }
    return Number{static_cast<int>(id.value)};
  });

  Ref<Number> first = numbers.acquire(AssetId{1});
  CHECK(first.state() == ResourceState::Failed);
  CHECK(mentions(first.error(), "boom"));

  Ref<Number> second = numbers.acquire(AssetId{2});
  CHECK(second.state() == ResourceState::Failed);
  CHECK(mentions(second.error(), "threw"));

  Ref<Number> third = numbers.acquire(AssetId{3}); // the cache is still fine
  CHECK(third.isReady());
  CHECK(third.get()->value == 3);
  CHECK(numbers.size() == 3);
}

// A random mix of acquiring, releasing, copying, collecting, reloading and changing the files, checked
// against a plain model after every step: what is cached, the counts, the data, the versions, which
// handles are dead, how many loads happened and how many instances are alive.
TEST_CASE("randomized_cache_operations_match_a_plain_model") {
  constexpr int idCount = 12;
  struct Entry {
    bool cached = false;
    int refs = 0;
    bool ready = false;
    std::string text;
    std::uint32_t version = 0;
  };

  std::mt19937 rng(0xCAC4E);
  Source source;
  int const baseline = Blob::live;
  BlobCache cache(source.loader());
  Entry model[idCount];
  std::vector<std::pair<int, Ref<Blob>>> live;
  std::vector<Handle<Blob>> dead;
  std::size_t expectedLoads = 0;
  int serial = 0;
  bool ok = true;

  for (int i = 0; i < idCount; i += 2) {
    source.files[static_cast<std::uint64_t>(i)] = "start " + std::to_string(i);
  }

  auto forget = [&](Entry &entry) {
    entry.cached = false;
    entry.ready = false;
    entry.text.clear();
    entry.version = 0;
  };

  auto verify = [&]() {
    bool good = source.loads.size() == expectedLoads;
    int expectedLive = 0;
    std::size_t cachedCount = 0;
    std::size_t unreferenced = 0;
    for (int i = 0; i < idCount; ++i) {
      Entry const &entry = model[i];
      AssetId const id{static_cast<std::uint64_t>(i)};
      good = good && cache.contains(id) == entry.cached;
      good = good && cache.useCount(id) == static_cast<std::uint32_t>(entry.refs);
      if (entry.cached) {
        ++cachedCount;
        unreferenced += entry.refs == 0 ? 1 : 0;
        expectedLive += entry.ready ? 1 : 0;
      }
    }
    good = good && cache.size() == cachedCount;
    good = good && cache.unreferencedCount() == unreferenced;
    good = good && Blob::live - baseline == expectedLive;
    for (auto const &[index, ref] : live) {
      Entry const &entry = model[index];
      good = good && ref.state() == (entry.ready ? ResourceState::Ready : ResourceState::Failed);
      good = good && ref.version() == entry.version;
      if (entry.ready) {
        good = good && ref.get() != nullptr && ref.get()->text == entry.text;
      } else {
        good = good && ref.get() == nullptr;
      }
    }
    for (Handle<Blob> const &handle : dead) {
      good = good && !cache.isAlive(handle);
    }
    return good;
  };

  for (int step = 0; step < 20000 && ok; ++step) {
    unsigned const operation = rng() % 100;
    int const index = static_cast<int>(rng() % idCount);
    AssetId const id{static_cast<std::uint64_t>(index)};
    Entry &entry = model[index];
    auto const file = source.files.find(id.value);

    if (operation < 30) {
      if (!entry.cached) {
        ++expectedLoads;
        entry.cached = true;
        entry.ready = file != source.files.end();
        entry.text = entry.ready ? file->second : std::string();
        entry.version = entry.ready ? 1 : 0;
      }
      ++entry.refs;
      live.emplace_back(index, cache.acquire(id));
    } else if (operation < 50) {
      if (!live.empty()) {
        std::size_t const pick = rng() % live.size();
        int const owner = live[pick].first;
        Handle<Blob> const handle = live[pick].second.handle();
        live.erase(live.begin() + static_cast<std::ptrdiff_t>(pick));
        if (--model[owner].refs == 0) {
          dead.push_back(handle);
          if (dead.size() > 64) {
            dead.erase(dead.begin());
          }
        }
      }
    } else if (operation < 60) {
      if (!live.empty()) {
        std::size_t const pick = rng() % live.size();
        Ref<Blob> copy = live[pick].second;
        int const owner = live[pick].first;
        ++model[owner].refs;
        live.emplace_back(owner, std::move(copy));
      }
    } else if (operation < 70) {
      std::size_t expectedFreed = 0;
      for (Entry &candidate : model) {
        if (candidate.cached && candidate.refs == 0) {
          forget(candidate);
          ++expectedFreed;
        }
      }
      ok = ok && cache.collect() == expectedFreed;
    } else if (operation < 80) {
      bool expectedResult = false;
      if (entry.cached && entry.refs == 0) {
        forget(entry);
      } else if (entry.cached) {
        ++expectedLoads;
        if (file != source.files.end()) {
          expectedResult = true;
          entry.ready = true;
          entry.text = file->second;
          ++entry.version;
        }
      }
      ok = ok && cache.reload(id) == expectedResult;
    } else {
      if (file != source.files.end() && (rng() & 1u) != 0) {
        source.files.erase(file);
      } else {
        source.files[id.value] = "text " + std::to_string(++serial);
      }
    }
    ok = ok && verify();
  }

  live.clear();
  cache.collect();
  CHECK(ok);
  CHECK(cache.size() == 0);
  CHECK(Blob::live == baseline);
}
