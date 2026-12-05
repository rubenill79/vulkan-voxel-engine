#pragma once

#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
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
#include "Planet/ChunkField.hpp"
#include "Planet/EditSummary.hpp"
#include "Planet/Edits.hpp"
#include "Planet/HandOver.hpp"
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
 * **The voxels near the camera** (Docs/adr/017-streaming-chunks-and-the-hand-over.md, section F), when the planet entry has a `voxels` entry and the camera is within reach of the ground
 * (its height above the ground under it less than the load radius with the steepest slope added): a `planet::ChunkField` loads the chunks around the camera on the jobs, their meshes are
 * put in a pool of this class's own (category `render.chunks`) as the staging ring has room, a chunk made again after an edit of the generator replaces the old one when its copy has
 * completed, and the field is let go, with its chunks, when the camera has left (a margin of the keep distance and 128 m, so that it does not come and go). **While there are chunks the
 * tiles are drawn with the hand-over** (`scene::HandOverDraw`: a tile `drop` metres lower inside the ring, rising to its own height as the chunks fade out), and the chunks with their own
 * half of it, so that a chunk that is not there yet is a patch of tile and not a hole.
 *
 * **Edits** (Docs/adr/018-edits-overlay-and-far-summary.md, section G), when the planet has voxels: a `planet::EditOverlay` that the console's `planet` command changes (`crater`, `tower`, `edits save |
 * load | clear | status`). A change goes three ways at once, on the owner thread and between two `update`s: to the chunk field (`edited`: the chunks that may now differ are made again and the old
 * mesh stays on show until the new one's copy has completed), to the far summary (`planet::EditSummaryTable::update`, 0.4 to 0.5 ms for each column it touches, on the jobs, waited for) and so to the
 * streamer (`setSummary`: a tile job that an edit overtakes is dropped), and to the tiles that are resident (those the summary can reach are asked for again, each keeping its old mesh until the new one
 * has copied). A tile made with a summary has its heights moved, its `v` marked (the ramp's three rows: dug, as made, built) and **a `sink`**, the metres more it goes under the chunks inside the ring,
 * so that a crater's floor is never hidden by the smoothed tile. A new program (an edit of the generator) makes the summary again from the whole overlay.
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
  void draw(scene::SceneList &list, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera, scene::DrawLight const &light = {}) const;

  /** @brief A section of the Scene window: the selection, the streaming, the memory, how long the selection took, and the compiler's complaint if there is one. */
  void widgets() const;

  bool hasPlanet() const noexcept { return config_.has_value(); }
  /** @brief The height of the ground above the reference radius in a direction (a unit vector in the planet's frame), as it is drawn: one sample of the graph. 0 with no program. */
  double groundHeight(glm::dvec3 const &direction) const;
  /** @brief Why the tiles are not following the document (empty when they are). */
  std::string problem() const;
  /** @brief The generator's document, if the scene has a planet and the file read. */
  edit::Document *document() const noexcept { return document_.get(); }

  /** @name Edits (ADR 018). @{ */
  /** @brief The overlay of the planet's voxels, or null for a planet of tiles only. */
  planet::EditOverlay *overlay() noexcept { return overlay_.get(); }
  /**
   * @brief Make these edits and tell the chunks, the far summary and the tiles: the one entry that every command goes through. All or nothing (the overlay's refusals are the error).
   * Owner thread, between two `update`s.
   */
  std::expected<planet::EditChange, std::string> applyEdits(std::span<planet::CellEdit const> edits);
  /** @brief Replace every edit (a load) and tell the same. */
  std::expected<planet::EditChange, std::string> replaceEdits(std::span<planet::CellEdit const> edits);
  /** @brief Remove every edit and tell the same. */
  planet::EditChange clearEdits();
  /** @brief The cell `metres` ahead of the camera along the ground (its face, `i` and `j`; `k` is the camera's own layer), as of the last `update`: where the console puts what it makes. */
  planet::Cell cellAhead(double metres) const;
  /** @brief The console's `planet` command: `crater [radius]`, `tower [half-width [height]]` and `edits [status | save [file] | load [file] | clear]`. The text on success, the reason on a refusal. */
  std::expected<std::string, std::string> editCommand(std::span<std::string const> arguments);
  /** @brief The far summary as of the last edit (never null once the planet has a program; empty with no edits). */
  std::shared_ptr<planet::EditSummary const> summary() const noexcept { return summary_; }
  /** @brief Resident tiles that are waiting for a copy made with the latest summary (those an edit reached and the streamer has not yet replaced). */
  std::size_t tilesAwaitingEdits() const;
  /** @brief How long the last change took on the owner thread (the field's mark, the summary's update, the tiles' marks), and the longest. */
  double editMicroseconds() const noexcept { return editMicroseconds_; }
  double longestEditMicroseconds() const noexcept { return longestEditMicroseconds_; }
  /** @} */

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

  /** @name The voxels, as of the last `update`. @{ */
  /** @brief Whether the chunk field exists: the planet has voxels and the camera is within reach of the ground. */
  bool voxelsActive() const noexcept { return field_ != nullptr; }
  /** @brief Chunks with faces that are held (drawn or on their way), and the bytes of their meshes. */
  std::size_t residentChunks() const noexcept { return chunks_.size(); }
  std::uint64_t chunkBytes() const noexcept { return chunkBytes_; }
  std::size_t chunksWaitingForRoom() const noexcept { return chunkPending_.size(); }
  planet::FieldStats fieldStats() const { return field_ ? field_->stats() : planet::FieldStats{}; }
  /** @brief The whole chunk part of the last `update` (the field's update, the copies to the GPU and the housekeeping), and the longest of each since the field was made. */
  double chunkUpdateMicroseconds() const noexcept { return chunkUpdateMicroseconds_; }
  double longestChunkUpdateMicroseconds() const noexcept { return longestChunkUpdateMicroseconds_; }
  double longestChunkUploadMicroseconds() const noexcept { return longestChunkUploadMicroseconds_; }
  /** @brief How many chunks are drawn this frame (`draw` counts them) and how many tiles carry the hand-over. */
  std::size_t chunksDrawn() const noexcept { return chunksDrawn_; }
  /** @brief The camera's height above the ground under it (metres) as of the last `update`, 0 with no program. */
  double heightAboveGround() const noexcept { return heightAboveGround_; }
  /** @} */

private:
  /** One mesh on the GPU: where its middle is in the planet's frame, how many vertices, how many bytes, and which compile of the document made it. */
  struct Held {
    rhi::Mesh mesh;
    glm::dvec3 centre{0.0};
    std::uint32_t vertices = 0;
    std::uint64_t bytes = 0;
    std::uint64_t generation = 0;
    /** The overlay's revision the far summary this mesh was made from had (tiles only), and the metres it sinks more under the chunks. */
    std::uint64_t editRevision = 0;
    float sink = 0.0f;
  };
  /** A tile: the mesh that is drawn, and the one that is replacing it (made again after an edit) until its copy has completed. */
  struct Resident {
    std::optional<Held> current;
    std::optional<Held> next;
    /** The summary revision an edit that can reach this tile asked for: a mesh made from an older one is out of date (tiles only). */
    std::uint64_t needRevision = 0;
  };

  void adoptGraph(std::string const &path);
  void dropGraph();
  void holdRamp(std::string const &path);
  void compile();
  void clearTiles();
  void upload();
  void settle(Resident &tile);
  void release(Held const &held);
  void releaseChunk(Held const &held);
  void updateChunks(glm::dvec3 const &position);
  /** Tells the field, the summary and the tiles that the overlay changed (`change` is what it said). */
  void editsChanged(planet::EditChange const &change);
  /** Makes the overlay for the planet's lattice (the edits of another lattice are dropped, with a warning) and the summary table for the program. */
  void makeOverlay();
  void makeSummary();
  void markTilesStale(std::span<planet::ColumnKey const> columns);
  std::string editsStatus() const;
  std::filesystem::path editsPath(std::string_view argument) const;
  /** The camera's height above the ground under it, in metres: its distance from the centre, less the radius and the graph's height in that direction. */
  double groundHeightUnder(glm::dvec3 const &position) const;
  double shapeSlope() const noexcept { return config_ ? config_->shape.steepestSlope : 0.0; }
  void makeField();
  void clearChunks();
  void uploadChunks();
  std::uint64_t chunkBytesOf(Resident const &chunk) const;
  bool ready(planet::TileKey key) const;
  std::uint64_t bytesOf(Resident const &tile) const;

  app::Application &application_;
  rhi::Uploader &uploader_;
  textures::GpuTextures &textures_;
  editor::Workspace &workspace_;
  /** Tiles have their own pool, with pages that fit a tile (143 KB of vertices and 104 KB of indices at 64 cells), so that a page is not half empty. */
  rhi::MeshPool pool_;
  /** Chunks have a pool of their own too: a surface chunk is about 1,000 faces, 128 KB of vertices and 24 KB of indices. */
  rhi::MeshPool chunkPool_;
  memory::Category *category_ = nullptr;
  memory::Category *chunkCategory_ = nullptr;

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
  /** The chunks that have faces, by key (the field knows the empty ones and keeps no mesh: this is where the GPU copies are). */
  std::map<planet::ChunkKey, Resident> chunks_;
  /** Finished chunks waiting for room in the staging ring, in the order the field handed them out. */
  std::deque<planet::ChunkBuilt> chunkPending_;
  std::uint32_t chunkFramesWaiting_ = 0;
  std::uint64_t chunkBytes_ = 0;
  /** The generation whose chunks were last swept out of the table (older ones that the new field never replaced). */
  std::uint64_t sweptGeneration_ = 0;
  glm::dvec3 cameraPosition_{0.0};
  /** Where the camera looks, in the planet's frame (a unit vector). */
  glm::dvec3 cameraForward_{0.0, 0.0, -1.0};
  double heightAboveGround_ = 0.0;
  double chunkUpdateMicroseconds_ = 0.0;
  double longestChunkUpdateMicroseconds_ = 0.0;
  double longestChunkUploadMicroseconds_ = 0.0;
  mutable std::size_t chunksDrawn_ = 0;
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

  /** The edits, for the planet's lattice; null when the planet has no voxels. */
  std::unique_ptr<planet::EditOverlay> overlay_;
  /** The far summary of the overlay for the program: made again whole when the program changes, by column when the overlay does. */
  std::unique_ptr<planet::EditSummaryTable> summaryTable_;
  std::shared_ptr<planet::EditSummary const> summary_;
  double editMicroseconds_ = 0.0;
  double longestEditMicroseconds_ = 0.0;
  /** Where the console command was registered finds the view through this (the console outlives the view). */
  std::shared_ptr<PlanetView *> self_;

  std::unique_ptr<planet::TileStreamer> streamer_;
  /** The chunks' field, with its own jobs: after the streamer, so that both are let go with the pools and the tables still there. */
  std::unique_ptr<planet::ChunkField> field_;
};

} // namespace game
