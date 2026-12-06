#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "Assets/AssetResources.hpp"
#include "Atmosphere/AtmospherePass.hpp"
#include "Edit/Document.hpp"
#include "Frame/FrameInput.hpp"
#include "Frame/Viewer.hpp"
#include "Input/Actions.hpp"
#include "Models/GpuModels.hpp"
#include "Models/ModelBinary.hpp"
#include "RHI/MeshPool.hpp"
#include "Resources/ResourceCache.hpp"
#include "Rings/RingPass.hpp"
#include "Scene/ScenePass.hpp"
#include "Exposure/Exposure.hpp"
#include "Stars/CatalogueFile.hpp"
#include "Stars/StarPass.hpp"
#include "PlanetView.hpp"
#include "SceneBodies.hpp"
#include "SceneData.hpp"
#include "SceneEclipses.hpp"
#include "SceneState.hpp"
#include "TerrainView.hpp"
#include "Textures/GpuTextures.hpp"
#include "Textures/TextureBinary.hpp"
#include "Universe/Bodies.hpp"
#include "Workspace/Workspace.hpp"

/**
 * @file
 * The first scene in a window (Docs/adr/012-input-ui-and-gpu-timing.md, section H): `scenes/demo.scene.json` read as an asset (an edit rebuilds the scene
 * while it runs), its models held on the GPU, the keyboard and the mouse turned into `Controls` for a `SceneState`, and the scene and present passes added
 * to each frame's graph. What the viewer gives it is the device, the services and the window; this is the game's part.
 *
 * **The scene file is edited in the window** (Docs/adr/013-inspector-and-undo.md, section H): the scene is a working copy of the file, an `edit::Document`
 * that an inspector window shows with undo, redo and Save (Ctrl+Z, Ctrl+Y, Ctrl+S, into the editor layer, so the file in the game's folder is never
 * touched). The `SceneState` is rebuilt from the *document*, whenever its revision goes up; the file on disk reaches the document through `sync`, which
 * replaces a clean copy, adopts the editor's own save coming back, and puts a banner up when the file changed under edits that are not saved.
 */
namespace game {

class SceneView {
public:
  /** @brief Register the camera's actions, make the GPU services and read the scene. The reason for a failure is a sentence (a scene that does not read is one). */
  static std::expected<std::unique_ptr<SceneView>, std::string> create(frame::Viewer &viewer, std::string scenePath);

  ~SceneView();
  SceneView(SceneView const &) = delete;
  SceneView &operator=(SceneView const &) = delete;

  /** @name The viewer's hooks. @{ */
  /** Captures the cursor while the right button is held, applies an edited scene file, and lets the models' GPU copies move on. */
  void beforeFrame(frame::Viewer &viewer, frame::LoopState &state);
  /** Moves the camera and the clock from this frame's input and adds the scene and present passes. */
  void draw(frame::FrameInput const &input);
  /** The scene's own window, shown with the debug windows. */
  void widgets();
  /** @} */

  SceneState const &state() const noexcept { return state_; }

  /** @brief The `system` console command's answer (ADR 022): `list` (the default) or `body <name>`; an error is a sentence. */
  std::expected<std::string, std::string> systemCommand(std::span<std::string const> arguments) const;

private:
  SceneView(frame::Viewer &viewer, std::string scenePath);

  std::expected<void, std::string> registerActions();
  Controls controlsFrom(input::InputState const &input) const;
  /** Follow the file on disk with the document, and the document with the scene: rebuild when the copy's revision has gone up. */
  void applyEdits();
  /** Make the scene of `file` (the last good one stays if it is not usable) and hold the models it names. */
  bool rebuild(SceneFile const &file);
  /** Make the sky the scene's `stars` entry names (ADR 021): the made sky goes to the star pass at once and a catalogue asset when it is ready (`updateStars`). */
  void configureStars();
  /** Put a catalogue asset on the GPU when it has been read or has been read again. */
  void updateStars();
  /**
   * Hold the system document the scene names (ADR 022): read as an asset and kept as a working copy in a window of the workspace, like the scene's own file. An empty path drops it. False
   * (and `lastError_` says why) when the document cannot be read; a path that is already held is left as it is.
   */
  bool adoptSystem(std::string const &path);
  /** The working copy of the system, or null when the scene names none. */
  universe::SystemFile const *systemData() const;

  frame::Viewer &viewer_;
  std::string scenePath_;

  // Destroyed in reverse: the scene's reference before the cache it came from, the GPU models before their pool and the resources they read.
  assets::AssetResources<models::ModelBinary> modelResources_;
  assets::AssetResources<SceneFile> sceneResources_;
  assets::AssetResources<textures::TextureBinary> textureResources_;
  assets::AssetResources<stars::Catalogue> starResources_;
  assets::AssetResources<universe::SystemFile> systemResources_;
  rhi::MeshPool pool_;
  std::unique_ptr<models::GpuModels> gpuModels_;
  /** The terrain tile's ramp (a picture that is not part of a model). */
  std::unique_ptr<textures::GpuTextures> gpuTextures_;
  std::unique_ptr<scene::ScenePass> pass_;
  /** The atmosphere's three passes (ADR 020): added between the scene and the present passes while the camera is within reach of a planet that has air. */
  std::unique_ptr<atmosphere::AtmospherePass> airPass_;
  /** The star pass (ADR 021), added between the scene and the atmosphere while the scene has a `stars` entry. */
  std::unique_ptr<stars::StarPass> starPass_;
  std::unique_ptr<rings::RingPass> ringPass_;
  rings::RingStats ringStats_;
  resources::Ref<SceneFile> sceneRef_;
  /** The catalogue asset the entry names, held while it does. */
  resources::Ref<stars::Catalogue> starRef_;
  /** The system document the scene names (ADR 022), as the resource and as a working copy: the copy is declared before the workspace that shows it, so that it is destroyed after it. */
  resources::Ref<universe::SystemFile> systemRef_;
  std::string systemPath_;
  std::unique_ptr<edit::Document> systemDocument_;
  std::uint64_t systemRevision_ = 0;
  /** Measures the light the camera stands in on a job (a query is 10 ms: not for a frame). */
  std::unique_ptr<exposure::LightMeter> lightMeter_;
  /** The working copy of the scene file and the editor that shows it (the workspace is declared after the document, so it is destroyed first). */
  std::unique_ptr<edit::Document> document_;
  std::unique_ptr<editor::Workspace> workspace_;
  /** The scene's tile of a generator, if the scene file has one; declared after the workspace it has a document in, so that it is destroyed first. */
  std::unique_ptr<TerrainView> terrain_;
  /** The scene's planet (far terrain on a sphere), if the scene file has one; declared after the workspace for the same reason. */
  std::unique_ptr<PlanetView> planet_;
  /** The revision of `document_` that `state_` was last built from. */
  std::uint64_t appliedRevision_ = 0;
  std::string lastError_;
  /** The console's command finds this view through a pointer that the destructor takes away (the console outlives the view). */
  std::shared_ptr<SceneView *> self_;

  SceneState state_;
  std::set<std::string> held_;

  // What the passes read when the frame is recorded: they must outlive `Executor::run`, so they live here and not in `draw`.
  scene::SceneList list_;
  scene::FrameConstants constants_{};
  scene::SceneStats stats_;
  atmosphere::AtmosphereConstants airConstants_{};
  atmosphere::AtmosphereStats airStats_;
  /** The camera's height over the planet and the sun's height over the horizon there, for the Scene window; `airOn_` is whether this frame had an atmosphere. */
  bool airOn_ = false;
  double airHeight_ = 0.0;
  double sunElevation_ = 0.0;
  /** Set from the Scene window: the passes are left out (to see the scene without the air). */
  bool airDisabled_ = false;
  bool presented_ = false;
  float exposure_ = 1.0f;

  /** @name The stars and the exposure that follows the light (ADR 021). @{ */
  /** The made sky on the GPU now, the catalogue path asked for and the version of it that is on the GPU. */
  std::optional<stars::ProceduralSky> appliedSky_;
  std::string starCatalogue_;
  std::optional<std::uint32_t> starVersion_;
  std::string starError_;
  /** Whether the scene has a `stars` entry and the player has not turned the stars off with the checkbox. */
  bool starsOn_ = false;
  bool starsDisabled_ = false;
  stars::StarConstants starConstants_{};
  stars::StarStats starStats_;
  /** The system's bodies as the last frame's camera saw them (ADR 024): the points among them, and the numbers the Scene window shows. */
  std::vector<BodyView> bodies_;
  stars::StarStats pointStats_;
  /** What the system's bodies covered of the star in the last frame (ADR 028). */
  SceneShadows shadows_;
  /** The exposure the light of the scene has now (the eye's, after its adaptation), the one it is going to, and the light's ratio to the noon's; `autoExposureKnown_` is false until the first frame. */
  double autoExposure_ = 1.0;
  double exposureTarget_ = 1.0;
  double lightRatio_ = 1.0;
  bool autoExposureKnown_ = false;
  /** @} */

  // The camera's, the clock's and the places' actions.
  input::ActionId left_, right_, forward_, back_, up_, down_, boost_, warpFaster_, warpSlower_;
  std::vector<input::ActionId> places_;

  // What the window asked for with the mouse, to be applied to the next step.
  std::optional<std::size_t> pendingGoTo_;
  int pendingWarp_ = 0;
};

} // namespace game
