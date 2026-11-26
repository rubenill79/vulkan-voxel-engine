#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "App/Application.hpp"
#include "Assets/AssetResources.hpp"
#include "Edit/Document.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Program.hpp"
#include "Memory/Category.hpp"
#include "Planet/Residency.hpp"
#include "Planet/Select.hpp"
#include "Planet/Stream.hpp"
#include "RHI/Device.hpp"
#include "RHI/MeshPool.hpp"
#include "RHI/Upload.hpp"
#include "Resources/ResourceCache.hpp"
#include "Scene/SceneTypes.hpp"
#include "SceneData.hpp"
#include "Textures/GpuTextures.hpp"
#include "Workspace/Workspace.hpp"

/**
 * @file
 * The far terrain of a planet in the scene (Docs/adr/015-far-terrain-on-a-sphere.md, sections F and G): the scene file's `planet` entry names a generator document that
 * gives a height at a point of a sphere, read as an asset and kept as a working copy that a window of the editor shows (the workspace's second document, with its own
 * history). Once a frame, in this order, on the owner thread:
 *
 * 1. **the document** follows the file and the file's edits, and a revision that compiles becomes the program the tiles are made from (**one that does not keeps the last
 *    tiles** and says why in the Scene window, in the compiler's words);
 * 2. **the selection** (`planet::selectTiles`, pure) chooses the leaves for the camera, taken into the planet's frame;
 * 3. **the streamer** (`planet::TileStreamer`, on the jobs) is asked for the tiles that are missing, the coarsest first and the nearest first within a level, and hands back
 *    the ones that finished, whose meshes are put in a pool of this class's own (sized for tiles, not for models) as the staging ring has room;
 * 4. **the cover** (`planet::coverWithReady`) says what is drawn: a leaf that is ready, or its finest ready ancestor, so that a descent shows a coarser picture for a few frames
 *    and never a hole; a tile made again after an edit replaces the old one only when its copy has completed, so the picture never blinks;
 * 5. **the residency** (`planet::Residency`) keeps what the frame used and drops the least recently used past the budget, in a `memory::Category` named `render.tiles`.
 *
 * It also answers `groundHeight`, which the scene's speed law asks (the height of the ground under the camera, one sample of the graph). Owner thread only.
 */
namespace game {

class PlanetView {
public:
  PlanetView(app::Application &application, rhi::Device &device, rhi::Uploader &uploader, textures::GpuTextures &textures, editor::Workspace &workspace);
  /** @brief Takes the generator's document out of the workspace and waits for the jobs that run. */
  ~PlanetView();
  PlanetView(PlanetView const &) = delete;
  PlanetView &operator=(PlanetView const &) = delete;

  /** @brief The scene's planet entry as it is now (a scene that was rebuilt): a new document if the path changed, new tiles if the shape did, nothing if neither. */
  void configure(std::optional<ResolvedPlanet> const &planet);

  /** @brief Once a frame: follow the file and the document, and compile a revision that changed. */
  void beforeFrame();

  /** @brief Once a frame, after the camera moved and before the uploader records: select, ask for tiles, take the finished ones, work out what is drawn, keep within the budget. */
  void update(universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera, float aspect, std::uint32_t viewportHeight);

  /** @brief Add the tiles that are on show to the frame's draws. */
  void draw(scene::SceneList &list, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera) const;

  /** @brief A section of the Scene window: the selection, the streaming, the memory, how long the selection took, and the compiler's complaint if there is one. */
  void widgets() const;

  bool hasPlanet() const noexcept { return config_.has_value(); }
  /** @brief The height of the ground above the reference radius in a direction (a unit vector in the planet's frame), as it is drawn: one sample of the graph. 0 with no program. */
  double groundHeight(glm::dvec3 const &direction) const;
  /** @brief Why the tiles are not following the document (empty when they are). */
  std::string problem() const;
  /** @brief The generator's document, if the scene has a planet and the file read. */
  edit::Document *document() const noexcept { return document_.get(); }

  /** @name What the last `update` did, for the Scene window and `--scene-check`. @{ */
  planet::Selection const &selection() const noexcept { return selection_; }
  planet::Cover const &cover() const noexcept { return cover_; }
  std::size_t residentTiles() const noexcept { return tiles_.size(); }
  std::uint64_t residentBytes() const noexcept { return residency_.bytes(); }
  std::size_t tilesWaitingForRoom() const noexcept { return pending_.size(); }
  planet::StreamStats streamStats() const { return streamer_ ? streamer_->stats() : planet::StreamStats{}; }
  double selectMicroseconds() const noexcept { return selectMicroseconds_; }
  double updateMicroseconds() const noexcept { return updateMicroseconds_; }
  /** @} */

private:
  /** One mesh on the GPU: where its middle is in the planet's frame, how many vertices, how many bytes, and which compile of the document made it. */
  struct Held {
    rhi::Mesh mesh;
    glm::dvec3 centre{0.0};
    std::uint32_t vertices = 0;
    std::uint64_t bytes = 0;
    std::uint64_t generation = 0;
  };
  /** A tile: the mesh that is drawn, and the one that is replacing it (made again after an edit) until its copy has completed. */
  struct Resident {
    std::optional<Held> current;
    std::optional<Held> next;
  };

  void adoptGraph(std::string const &path);
  void dropGraph();
  void holdRamp(std::string const &path);
  void compile();
  void clearTiles();
  void upload();
  void settle(Resident &tile);
  void release(Held const &held);
  bool ready(planet::TileKey key) const;
  std::uint64_t bytesOf(Resident const &tile) const;

  app::Application &application_;
  rhi::Uploader &uploader_;
  textures::GpuTextures &textures_;
  editor::Workspace &workspace_;
  /** Tiles have their own pool, with pages that fit a tile (143 KB of vertices and 104 KB of indices at 64 cells), so that a page is not half empty. */
  rhi::MeshPool pool_;
  memory::Category *category_ = nullptr;

  // The reference before the cache it came from; the streamer last among those that hold jobs, so that it waits for them while everything else is still there.
  assets::AssetResources<gen::GraphFile> graphResources_;
  resources::Ref<gen::GraphFile> graphRef_;
  std::unique_ptr<edit::Document> document_;
  std::string graphError_;
  std::string compileProblem_;
  std::optional<ResolvedPlanet> config_;
  std::string heldRamp_;
  std::uint32_t rampSlot_ = models::noTexture;

  std::shared_ptr<gen::Program const> program_;
  std::size_t entry_ = 0;
  std::uint64_t compiledRevision_ = ~std::uint64_t{0};
  bool needCompile_ = false;
  /** Counts the programs made; a tile made from an older one is replaced when it is wanted. */
  std::uint64_t generation_ = 0;

  std::map<planet::TileKey, Resident> tiles_;
  planet::Residency residency_;
  /** Finished tiles waiting for room in the staging ring. */
  std::deque<planet::TileBuilt> pending_;
  std::uint32_t framesWaiting_ = 0;
  std::vector<planet::TileKey> previousLeaves_;
  planet::Selection selection_;
  planet::Cover cover_;
  std::uint64_t frame_ = 0;
  double selectMicroseconds_ = 0.0;
  double updateMicroseconds_ = 0.0;
  std::uint64_t tilesMade_ = 0;
  std::uint64_t tilesDropped_ = 0;

  std::unique_ptr<planet::TileStreamer> streamer_;
};

} // namespace game
