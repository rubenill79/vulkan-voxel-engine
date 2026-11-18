#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "App/Application.hpp"
#include "Assets/AssetResources.hpp"
#include "Edit/Document.hpp"
#include "Gen/Graph.hpp"
#include "Gen/TileMesh.hpp"
#include "Gen/TilePreview.hpp"
#include "RHI/MeshPool.hpp"
#include "RHI/Upload.hpp"
#include "Resources/ResourceCache.hpp"
#include "Scene/SceneTypes.hpp"
#include "SceneData.hpp"
#include "Textures/GpuTextures.hpp"
#include "Workspace/Workspace.hpp"

/**
 * @file
 * The tile of a generator in the scene (Docs/adr/014-generation-graph.md, section E): the scene file's `terrain` entry names a generator document, which is
 * read as an asset, kept as a working copy that a window of the editor shows (a second document in the same workspace, with its own history), and compiled
 * into a tile of samples on the job system each time the copy's revision or the tile moves. What comes out is a mesh (made on the job: `gen::buildTileMesh`)
 * that this puts in the mesh pool and the scene draws like an object, camera-relative, in the frame the entry names. **A document that does not compile keeps
 * the last tile** and says why in the Scene window, in the compiler's own words.
 *
 * Owner thread only, like the frame; the pieces and the mesh run on the pool.
 */
namespace game {

class TerrainView {
public:
  TerrainView(app::Application &application, rhi::MeshPool &pool, rhi::Uploader &uploader, textures::GpuTextures &textures, editor::Workspace &workspace);
  /** @brief Takes the generator's document out of the workspace and waits for the jobs that run. */
  ~TerrainView();
  TerrainView(TerrainView const &) = delete;
  TerrainView &operator=(TerrainView const &) = delete;

  /** @brief The scene's terrain entry as it is now (a scene that was rebuilt): a new document if the path changed, a new tile if the tile did, nothing if neither. */
  void configure(std::optional<ResolvedTerrain> const &terrain);

  /** @brief Once a frame, before the uploader records: follow the file and the document, ask for a tile when something moved, take a finished one and put it on the GPU. */
  void beforeFrame();

  /** @brief Add the tile that is on show to the frame's draws (nothing before the first one is ready). */
  void draw(scene::SceneList &list, universe::FrameTree const &tree, std::span<universe::Pose const> locals, scene::Camera const &camera) const;

  /** @brief A section of the Scene window: the tile, what the service has done, how long an edit took to show, and the compiler's complaint if there is one. */
  void widgets() const;

  bool hasTerrain() const noexcept { return config_.has_value(); }
  /** @brief A tile is on show. */
  bool shown() const noexcept { return shown_.has_value(); }
  /** @brief Why the tile is not following the document (empty when it is). */
  std::string problem() const;
  gen::TileServiceStats const serviceStats() const { return preview_.service().stats(); }
  /** @brief The generator's document, if the scene has a terrain and the file read. */
  edit::Document *document() const noexcept { return document_.get(); }

private:
  void adoptGraph(std::string const &path);
  void dropGraph();
  void holdRamp(std::string const &path);
  void takeResult();
  void upload();
  void noteRequest(std::uint64_t stamp);

  rhi::MeshPool &pool_;
  rhi::Uploader &uploader_;
  textures::GpuTextures &textures_;
  editor::Workspace &workspace_;

  // The reference before the cache it came from; the preview last, so that it waits for its jobs while everything else is still there.
  assets::AssetResources<gen::GraphFile> graphResources_;
  resources::Ref<gen::GraphFile> graphRef_;
  std::unique_ptr<edit::Document> document_;
  std::string graphError_;
  std::optional<ResolvedTerrain> config_;
  std::string heldRamp_;
  std::uint32_t rampSlot_ = models::noTexture;

  /** A finished tile's mesh, waiting for room in the staging ring; the one being copied; the one that is drawn. */
  std::shared_ptr<gen::TileMeshData const> pending_;
  std::uint64_t pendingStamp_ = 0;
  std::uint32_t pendingFrames_ = 0;
  std::optional<rhi::Mesh> staged_;
  std::uint64_t stagedStamp_ = 0;
  std::optional<rhi::Mesh> shown_;
  std::uint64_t shownStamp_ = 0;
  std::uint32_t shownVertices_ = 0;

  /** When each recent request was made, to say how long an edit took to be on the screen. */
  std::vector<std::pair<std::uint64_t, std::chrono::steady_clock::time_point>> requestedAt_;
  double lastLatencyMs_ = 0.0;
  std::uint64_t tilesShown_ = 0;

  gen::TilePreview preview_;
};

} // namespace game
