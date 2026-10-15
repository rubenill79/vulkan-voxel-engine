#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/AirMap.hpp"
#include "Engine/Buffer.hpp"
#include "Engine/CloudMap.hpp"
#include "Engine/Context.hpp"
#include "Engine/Device.hpp"
#include "Engine/DisplayHdr.hpp"
#include "Engine/GpuDraws.hpp"
#include "Engine/HdrOutput.hpp"
#include "Engine/Image.hpp"
#include "Engine/Lighting.hpp"
#include "Engine/Material.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/MeshPool.hpp"
#include "Engine/Mirror.hpp"
#include "Engine/MirrorMap.hpp"
#include "Engine/ModelData.hpp"
#include "Engine/ModelRenderer.hpp"
#include "Engine/OcclusionBuffer.hpp"
#include "Engine/OcclusionReducer.hpp"
#include "Engine/Particles.hpp"
#include "Engine/Pipeline.hpp"
#include "Engine/RayTracing.hpp"
#include "Engine/ShadowMap.hpp"
#include "Engine/SkyMap.hpp"
#include "Engine/Swapchain.hpp"
#include "Engine/Texture.hpp"
#include "Engine/Dlss.hpp"
#include "Engine/Fsr3.hpp"
#include "Engine/Upscaler.hpp"
#include "Engine/Xess.hpp"
#include "Engine/Window.hpp"

/**
 * @brief The render passes a draw item can take part in; combine them with |.
 */
enum DrawPass : uint8_t {
  /** @brief The scene as the camera sees it. */
  DRAW_MAIN = 1,
  /** @brief The sun's shadow map: the item casts shadows. */
  DRAW_SHADOW = 2,
  /**
   * @brief The scene as the camera sees it, but blended over what is behind it (water, glass) instead of
   * replacing it. Drawn after all the opaque items, and doesn't hide anything drawn after it.
   */
  DRAW_TRANSLUCENT = 4,
  /**
   * @brief Scenery drawn before everything else, in layers: the highest layer first, and after each layer the depth
   * buffer is cleared, so that whatever is drawn later (the next layer, then the main pass) paints over it wherever
   * it has anything to paint, and never fights it for depth. It casts no shadow. For terrain far away (see
   * FarTerrain), which the chunks and the finer terrain overlap.
   */
  DRAW_BACKDROP = 8,
  /**
   * @brief The reflections of the water: the scene as one or more mirrors (DrawItem::mirrors) see it, drawn into their own
   * pictures before the main pass. What an item is in a mirror (opaque, translucent or backdrop, drawn with the same pipeline
   * as in the main pass) is which of these three it has.
   */
  DRAW_MIRROR_OPAQUE = 16,
  DRAW_MIRROR_TRANSLUCENT = 32,
  DRAW_MIRROR_BACKDROP = 64,
  /**
   * @brief The scene as the camera sees it, for a chunk at the edge of the loaded world, which dissolves into the far terrain
   * (see ChunkFade): like DRAW_MAIN, but drawn after the items that are all there, with the pipeline that dissolves.
   */
  DRAW_MAIN_FADE = 128,
};

/**
 * @brief How many depth buckets the main pass sorts what it draws into (see DrawItem::depthBucket).
 */
constexpr int DEPTH_BUCKETS = 12;

/**
 * @brief One thing to draw this frame: where its mesh is, the material to draw it with, and where it is.
 *
 * Plain data, so that building and consuming thousands of them a frame costs no reference counting. Their
 * lifetimes are the builder's business instead: the pool gives a destroyed mesh's memory back only a few frames
 * later (see MeshPool), so a frame the GPU is still drawing is safe, and a material made by
 * Renderer::createMaterial() lives as long as the renderer. An item can be in the main pass (it is seen by the
 * camera), in the shadow pass (it may cast a shadow into what the camera sees, even from off screen), or both; the
 * shadow pass ignores the material.
 */
struct DrawItem {
  glm::mat4 model;
  Material const *material;
  MeshRange mesh;
  uint8_t passes = DRAW_MAIN | DRAW_SHADOW;
  /** @brief For DRAW_BACKDROP items: which layer of the backdrop it is in (higher layers are drawn first). */
  uint8_t layer = 0;
  /** @brief For the DRAW_MIRROR_* passes: which mirrors it is in (bit i is the i-th of the frame's mirrors). */
  uint8_t mirrors = 0;
  /**
   * @brief For a mesh with grouped faces (MeshRange::faceGroups): the directions of faces each pass draws (a set of
   * FaceDirection, see ALL_FACE_DIRECTIONS). The pass draws only the groups in its set; a mesh that isn't grouped is always
   * drawn whole. The main pass, the shadow pass, and each mirror have a set of their own.
   */
  uint8_t mainDirections = ALL_FACE_DIRECTIONS;
  /**
   * @brief For the main pass: how far from the camera the item is, in rings from 0 (the nearest) to DEPTH_BUCKETS - 1. The
   * pass draws the nearest ring first, so that the depth test stops what lies behind it before the fragment shader has
   * been run for it. Items that don't say are in the nearest.
   */
  uint8_t depthBucket = 0;
  uint8_t shadowDirections = ALL_FACE_DIRECTIONS;
  std::array<uint8_t, MAX_MIRRORS> mirrorDirections = {ALL_FACE_DIRECTIONS, ALL_FACE_DIRECTIONS, ALL_FACE_DIRECTIONS};
  /**
   * @brief For DRAW_TRANSLUCENT items: how far from the camera the middle of the item's place is. The see-through surfaces are
   * blended over what is already drawn, so they are drawn from the farthest to the nearest: what is behind a surface has to be under it.
   */
  float eyeDistance = 0.0f;
  /**
   * @brief For DRAW_MIRROR_TRANSLUCENT items: the same, from the mirrored camera of each mirror the item is in (a reflection blends its
   * see-through surfaces in the same way, so it draws them from the farthest to the nearest as seen from where it is).
   */
  std::array<float, MAX_MIRRORS> mirrorEyeDistance = {0.0f, 0.0f, 0.0f};
  /**
   * @brief For a chunk's opaque faces: whether the rays that trace reflections can hit it (it is within their reach of the camera, seen or not: a reflection shows
   * what is behind the camera too). It goes into the acceleration structure whatever passes it is in (see RayTracingOptions::reflections).
   */
  bool traced = false;
  /**
   * @brief The item is not drawn: it is only here for the structures that rays are traced against (what the GPU draws on its own, see GpuDraws, still has to be
   * given to them by the CPU, as a mesh and where it is). DRAW_SHADOW then says that it casts a shadow, and `traced` that reflection rays and the lamps' shadow rays hit it.
   */
  bool rayOnly = false;
};

/**
 * @brief What the renderer measured about its most recent frame.
 */
struct RenderStats {
  /** @brief CPU time blocked waiting for the GPU to finish an older frame, in milliseconds. */
  float fenceWaitMs = 0.0f;
  /** @brief CPU time blocked waiting for a swap chain image to become available, in milliseconds. */
  float acquireWaitMs = 0.0f;
  /** @brief CPU time turning the draw list into indirect draw commands and instance data, in milliseconds. */
  float buildDrawsMs = 0.0f;
  /** @brief CPU time recording the scene's commands (and resetting the fence and command buffer), in milliseconds. */
  float recordMs = 0.0f;
  /** @brief CPU time recording the overlay pass (e.g. the GUI), in milliseconds. */
  float overlayMs = 0.0f;
  /** @brief CPU time in queue submit + present (present can block on vsync), in milliseconds. */
  float presentMs = 0.0f;
  /** @brief GPU time the last completed frame took, in milliseconds; negative if unsupported or not yet known. */
  float gpuMs = -1.0f;
  /** @brief The part of gpuMs spent copying new meshes into the mesh pool. */
  float gpuUploadsMs = 0.0f;
  /** @brief The part of gpuMs spent culling the chunks' opaque meshes and making their draw commands (see GpuDraws). */
  float gpuCullMs = 0.0f;
  /** @brief The part of gpuMs spent drawing the sun's shadow map (or building the acceleration structures that traced shadows use instead). */
  float gpuShadowMs = 0.0f;
  /** @brief What the ray tracing side did in the frame (see RayTracing); all zero while shadows are not traced. */
  RayTracingStats rayTracing;
  /** @brief Whether the sun's shadows were traced in the frame. */
  bool tracedShadows = false;
  /**
   * @brief The part of gpuMs spent drawing the reflections of the water, and working out the clouds' pattern and the shafts of light
   * that they and the scene use.
   */
  float gpuMirrorMs = 0.0f;
  /** @brief How many reflections were drawn in the frame. */
  uint32_t mirrorPasses = 0;
  /** @brief The triangles drawn into those reflections (in every one), counted from the draw list. */
  uint64_t mirrorTriangles = 0;
  /** @brief How much of the reflections' pictures is drawn, on average (1: all of it; less when only the part that the water on the screen reads is). */
  float mirrorArea = 1.0f;
  /**
   * @brief The part of gpuMs spent waiting for the swap chain image to be free to draw into. The GPU has work
   * ready and nothing to do until the display lets go of the image, which is how vsync and the window system show
   * up on the GPU's side.
   */
  float gpuImageWaitMs = 0.0f;
  /** @brief The part of gpuMs spent drawing the scene (chunks, water, debug lines). */
  float gpuSceneMs = 0.0f;
  /**
   * @brief The parts of gpuSceneMs, in the order they are drawn: the sky; the backdrop (the far terrain); the chunks' opaque surfaces
   * and the plants; the water and the other see-through surfaces; and the clouds. (The rest of the scene is the picture being resolved
   * and reduced for the occlusion culling.)
   */
  float gpuSkyMs = 0.0f;
  float gpuBackdropMs = 0.0f;
  float gpuChunksMs = 0.0f;
  float gpuWaterMs = 0.0f;
  float gpuCloudsMs = 0.0f;
  /** @brief The part of gpuMs spent drawing the overlay (the GUI). */
  float gpuOverlayMs = 0.0f;
  float gpuUpscaleMs = 0.0f; // the upscaler's passes (the end of STAMP_SCENE_DONE's span: they are part of gpuSceneMs)
  /**
   * @brief How long the GPU sat with nothing to do between finishing the frame before and starting the last
   * completed one, in milliseconds; negative if not known yet.
   */
  float gpuIdleGapMs = -1.0f;
  /** @brief Draw calls recorded in the frame; one draw call draws many meshes that share a material and pool page. */
  uint32_t drawCalls = 0;
  /** @brief Meshes drawn in the frame (opaque and translucent ones). */
  uint32_t meshesDrawn = 0;
  /**
   * @brief Draw commands in the frame's indirect buffer, in all the passes: a mesh is one for each stretch of its faces that a pass
   * draws (see DrawItem::mainDirections), so a chunk with the faces that look away left out can be more than one.
   */
  uint32_t drawCommands = 0;
  /** @brief Triangles submitted in the frame. */
  uint32_t triangles = 0;
  /** @brief Meshes drawn into the shadow map in the frame. */
  uint32_t shadowMeshes = 0;
  /** @brief Draw calls recorded for the shadow map in the frame. */
  uint32_t shadowDrawCalls = 0;
  /** @brief Triangles submitted for the shadow map in the frame. */
  uint32_t shadowTriangles = 0;
  /** @brief Copies of models given to the frame (see Renderer::drawModel()), and how many of them the camera sees. */
  uint32_t modelInstances = 0;
  uint32_t modelsDrawn = 0;
  /** @brief Whether the GPU culled and drew the chunks' opaque meshes in the frame (see GpuDraws), and how many meshes are in its table. */
  bool gpuDraws = false;
  uint32_t gpuDrawEntries = 0;
};

/**
 * @brief A lamp: a light that shines in every direction from a point, and fades out to nothing at its radius (see Renderer::addPointLight()).
 */
struct PointLight {
  /** @brief Where it is, in the world. */
  glm::vec3 position{0.0f};
  /** @brief How far it reaches, in blocks: nothing farther away is lit by it. */
  float radius = 8.0f;
  /** @brief The color of its light, in linear light, with how bright it is multiplied in (1 at a block's distance lights a white surface fully). */
  glm::vec3 color{1.0f};
};

/** @brief How many lamps shine on the world in a frame: the ones nearest to the camera, when more are given. It must match MAX_POINT_LIGHTS in common.slang. */
constexpr uint32_t MAX_POINT_LIGHTS = 32;

/** @brief How many of the nearest lamps cast shadows, when they are traced (RayTracingOptions::lightShadows): a ray from every pixel to each of them. */
constexpr uint32_t MAX_LAMP_SHADOWS = 4;

/** @brief How far from the camera, in blocks, what casts the shadows of the lamps is put in the acceleration structure. */
constexpr float LAMP_SHADOW_REACH = 96.0f;

/**
 * @brief What the GPU's rays are used for (Renderer::setRayTracing()), when it has them (Renderer::isRayTracingAvailable()).
 */
struct RayTracingOptions {
  /**
   * @brief Whether the sun's shadows are found by tracing a ray from each surface to the sun, against the chunks and the models in range, instead of reading a shadow
   * map. They are exact (no resolution to run out of, no bias to fight), soft at the edge by the sun's size, and the shadow pass is not drawn.
   */
  bool shadows = false;
  /** @brief How big the sun looks for the soft edge of the shadows, in degrees across (the real one is half a degree; a bigger one is a softer shadow): 0 is hard. */
  float sunSize = 1.2f;
  /**
   * @brief How the soft edge of a shadow is found (1 to 32): 1 is one ray in a direction that differs from pixel to pixel (a dither of lit and shadowed pixels: almost as
   * cheap as a hard shadow), 2 two rays (three grades of light), and 3 or more are a middle ray and two probes for every pixel and, for a pixel at an edge, that many rays in all
   * (smoothest; the dearest, since the pixels at an edge hold up the ones shaded with them).
   */
  int shadowRays = 2;
  /** @brief How far from the camera, in blocks, what casts shadows is put in the structure: farther than that nothing is shadowed. */
  float distance = 384.0f;
  /**
   * @brief Whether the water and the ice mirror what is around them by rays instead of a picture drawn from the other side of the plane. A ray finds the chunk's
   * surface (the textured faces, in the acceleration structure beside the shadow casters) and the models, and shades what it hits like the world, with a shadow ray of its
   * own; what it does not reach shows the sky and the clouds. It saves the passes that draw the world again for each height of water, and shows what is behind the camera
   * and the ripples exactly; it only reaches as far as reflectionDistance, so far mountains are not in the water (they are in a mirror picture).
   */
  bool reflections = false;
  /** @brief How far a reflection ray goes, in blocks, and so how far from the camera the world is put in the structure for it (the far end fades into the sky). */
  float reflectionDistance = 256.0f;
  /**
   * @brief Whether the nearest lamps (MAX_LAMP_SHADOWS) cast shadows, found with a ray from each surface to the lamp, against the chunks and the models within
   * LAMP_SHADOW_REACH of the camera. Without it the light of a lamp goes through walls and under machines.
   */
  bool lightShadows = false;
  /**
   * @brief How much CPU time a frame may spend making the structures that rays are traced against, in milliseconds (0: no limit): when new land comes into range
   * hundreds are needed at once, each tens of microseconds of the driver's time, and what does not fit waits for the next frames (nearest first). Less is a
   * steadier frame and slower reflections and shadows of new land; see RayTracing::setBuildCpuBudget().
   */
  float buildBudgetMs = 2.0f;
  /**
   * @brief How much GPU memory the structures that rays are traced against may take, in megabytes (0: automatic, an eighth of the card's memory): the reflections put
   * every chunk within their range in them, which on a card with little memory is more than what the world leaves; what does not fit waits (nearest first). See
   * RayTracing::setMemoryBudget().
   */
  int memoryMegabytes = 0;
};

/**
 * @brief How the wireframe debug view shows the triangles the GPU is given (Renderer::setWireframeMode()).
 */
enum class WireframeMode : int {
  /** @brief The scene as usual. */
  Off,
  /**
   * @brief The scene as usual, with the outlines of its triangles drawn over it, each mesh (each chunk) in its own
   * color. Only what is visible is outlined; the far terrain is not.
   */
  Overlay,
  /**
   * @brief Only the outlines, on a dark background: every triangle that is drawn, the far terrain too, whatever is in front
   * of it. Shows what the GPU is given to draw, hidden caves and all; the faces of a chunk that look away from the camera are
   * not in it unless direction culling is off (see World::setDirectionCulling()).
   */
  Only,
};

/**
 * @brief Renders a flat list of draw items into the swap chain, one frame at a time.
 *
 * Knows nothing about entities or components: whatever owns the scene (entities today, terrain
 * chunks later) builds a DrawItem list and hands it over, already culled. Every mesh lives in the
 * renderer's MeshPool, so the renderer groups the list by material and pool page and draws each group
 * with a single indirect draw call, however many meshes it holds.
 */
class Renderer {
public:
  /**
   * @brief Create the swap chain, pipeline, descriptor pool and per-frame synchronization objects.
   * @param window The window to present to (must outlive the renderer).
   * @param context The Vulkan instance/surface (must outlive the renderer).
   * @param device The device to render on (must outlive the renderer).
   * @param shaderDirectory Where the compiled SPIR-V shaders are (see Pipeline).
   * @param shadowMapSize The width and height of the sun's shadow maps, in texels (one map per frame in flight).
   */
  Renderer(Window const &window, Context const &context, Device const &device,
           std::filesystem::path const &shaderDirectory, uint32_t shadowMapSize = 4096);

  /**
   * @brief Wait for the GPU to finish before any of the renderer's resources are destroyed.
   */
  ~Renderer();

  Renderer(Renderer const &) = delete;
  Renderer &operator=(Renderer const &) = delete;

  /**
   * @brief Create a material binding a texture to a descriptor set of this renderer's pool.
   * @param texture The texture to sample.
   * @param numbers The numbers about its surfaces, a texture with the same layers (see Material); none: the texture again.
   * @return The material. The renderer keeps it alive until it is destroyed itself (draw items point at materials
   * without owning them), so it is never freed early.
   */
  std::shared_ptr<Material> createMaterial(std::shared_ptr<Texture const> texture, std::shared_ptr<Texture const> numbers = nullptr);

  /**
   * @brief Choose whether the world's surfaces are lit as materials (a roughness and a metalness for each tile, a normal map from the tile's own picture, the sun's shine on
   * them and the sky's in them, wet ground that shines) or as flat colors lit by diffuse light alone, as before.
   */
  void setTerrainPbr(bool on) { terrainPbr = on; }

  /** @brief Whether the world's surfaces are lit as materials. */
  bool isTerrainPbr() const { return terrainPbr; }

  /**
   * @brief How much the plants (grass, ferns, flowers) lean and the foliage of the trees (BlockType::sways) moves in the wind that drives the clouds (Clouds::wind), from
   * 0 (they stand rigid) to 1. It is done in the vertex shader from the vertex's place and the time, so it costs nothing on the CPU.
   */
  void setPlantSway(float amount) { plantSway = amount; }

  /**
   * @brief Say which tiles (layers of the world's texture) are foliage that sways (World::getSwayTiles()): bit `tile & 31` of word `tile >> 5`.
   */
  void setSwayTiles(std::array<uint32_t, 4> const &tiles) { swayTiles = tiles; }

  /** @brief How much the plants sway. */
  float getPlantSway() const { return plantSway; }

  /**
   * @brief How strong the halos around lamps are, from 0 (none) to 1: each lamp given with addPointLight() gets a soft glow, all of it in the dark and a little by day
   * (glow.slang).
   */
  void setLampGlow(float amount) { lampGlow = amount; }

  /** @brief How strong the lamps' halos are. */
  float getLampGlow() const { return lampGlow; }

  /**
   * @brief How much of the smoke, steam and sparks that the emitters given with addEmitter() let out is drawn, from 0 (none) to 1 (all of it): the share of each emitter's
   * particles (particles.slang).
   */
  void setParticles(float amount) { particleAmount = amount; }

  /** @brief How much of the emitters' particles is drawn. */
  float getParticles() const { return particleAmount; }

  /**
   * @brief Choose the most anti-aliasing samples per pixel to draw with (the highest the GPU supports that is not more than this; at least two: the scene is resolved
   * from multisampled images). It takes effect at the start of the next frame: the pictures the scene is drawn into and the pipelines are made again.
   * @param maxSamples 2, 4, 8 ...; 0 means as many as the GPU supports. While a temporal upscaler is in use (the jitter anti-aliases) the scene is drawn with 2
   * whatever this says, which is the fewest it can be drawn with, and the count asked for comes back with the other upscalers.
   */
  void setMsaaSamples(uint32_t maxSamples) { msaaRequest = maxSamples; }

  /** @brief Tell the renderer which sample limit the device was made with (Engine's constructor does), so that the first frame does not make everything again. */
  void setInitialMsaaSamples(uint32_t maxSamples) {
    msaaRequest = maxSamples;
    appliedMsaaLimit = maxSamples;
  }

  /**
   * @brief Choose how big the picture the scene is drawn in is, compared with the window's: a smaller one costs the GPU less (in proportion to its area) and is blurrier,
   * stretched to the window's size afterwards (the menus and the picture's edges stay sharp: they are drawn at the window's size). It takes effect at the start of the next frame.
   * @param scale From 0.25 to 1.
   */
  void setRenderScale(float scale) { pendingRenderScale = std::clamp(scale, 0.25f, 1.0f); }

  /** @brief Get the render scale that is, or is about to be, used (1 when the surface can't be blitted to: see isRenderScaleSupported()). */
  float getRenderScale() const { return swapchain.supportsScaling() ? (pendingRenderScale ? *pendingRenderScale : swapchain.getRenderScale()) : 1.0f; }

  /**
   * @brief Choose how the scene is stretched to the window's size when it is drawn smaller (see setRenderScale()).
   * @param mode The upscaler; one the device can't run leaves the bilinear blit.
   */
  void setUpscaleMode(UpscaleMode mode) { upscaleMode = mode; }

  /** @brief Get the upscaler in use (the bilinear blit if the one chosen can't run; DLSS falls back to the built-in temporal upscaler). */
  UpscaleMode getUpscaleMode() const {
    if (!upscaler || !upscaler->isSupported()) {
      return UpscaleMode::Bilinear;
    }
    UpscaleMode mode = upscaleMode;
    if (mode == UpscaleMode::Dlss && !isDlssSupported()) {
      mode = UpscaleMode::Taau;
    }
    if (mode == UpscaleMode::Xess && !isXessSupported()) {
      mode = UpscaleMode::Taau;
    }
    if (mode == UpscaleMode::Fsr3 && !isFsr3Supported()) {
      mode = UpscaleMode::Taau;
    }
    if (mode == UpscaleMode::Taau && !isTemporalSupported()) {
      mode = UpscaleMode::Fsr1;
    }
    return mode;
  }

  /** @brief Get the upscaler that was asked for (it may be one the device can't run: getUpscaleMode() says what runs). */
  UpscaleMode getRequestedUpscaleMode() const { return upscaleMode; }

  /** @brief Whether the temporal upscaler can run on this device. */
  bool isTemporalSupported() const { return upscaler && upscaler->isTemporalSupported() && occlusionReducer.isSupported(); }

  /** @brief Whether the FSR 1 upscaler can run on this device. */
  bool isFsrSupported() const { return upscaler && upscaler->isSupported(); }

  /**
   * @brief Whether DLSS can be offered: this build has NVIDIA's library, the GPU is one that has the extensions it needs, the feature library is next to the executable and
   * DLSS did not fail to start (that is only known once it is chosen: getDlssProblem()).
   */
  bool isDlssSupported() const {
    return isTemporalSupported() && device.supportsDlss() && Dlss::isCompiledIn() && dlssLibraryPresent && !dlssFailed;
  }

  /**
   * @brief Choose the network DLSS runs (see Dlss::setPreset()): 0 for NVIDIA's default (transformer), 5 or 6 for the lighter convolutional ones (the start: 5). Applied
   * between frames.
   */
  void setDlssPreset(int preset) { dlssPresetRequest = preset; }

  /** @brief Get the DLSS network that was asked for. */
  int getDlssPreset() const { return dlssPresetRequest; }

  /** @brief What was wrong when DLSS was chosen and could not start (empty if nothing was). */
  std::string const &getDlssProblem() const { return dlssProblem; }

  /**
   * @brief Whether XeSS can be offered: this build has its headers, the GPU has the extensions and features it needs, libxess.dll is next to the executable and XeSS did
   * not fail to start (that is only known once it is chosen: getXessProblem()).
   */
  bool isXessSupported() const { return isTemporalSupported() && device.supportsXess() && Xess::isCompiledIn() && xessLibraryPresent && !xessFailed; }

  /** @brief What was wrong when XeSS was chosen and could not start (empty if nothing was). */
  std::string const &getXessProblem() const { return xessProblem; }

  /**
   * @brief Whether FSR 3 can be offered: this build has the FidelityFX API's headers, the GPU can write storage images without a format, amd_fidelityfx_vk.dll is next to
   * the executable and FSR 3 did not fail to start (that is only known once it is chosen: getFsr3Problem()).
   */
  bool isFsr3Supported() const { return isTemporalSupported() && device.supportsFsr3() && Fsr3::isCompiledIn() && fsr3LibraryPresent && !fsr3Failed; }

  /** @brief What was wrong when FSR 3 was chosen and could not start (empty if nothing was). */
  std::string const &getFsr3Problem() const { return fsr3Problem; }

  /**
   * @brief Set how much the upscaler sharpens (FSR 1's RCAS pass).
   * @param sharpness From 0 (not at all) to 1 (as much as it does).
   */
  void setUpscaleSharpness(float sharpness) { upscaleSharpness = std::clamp(sharpness, 0.0f, 1.0f); }

  /** @brief Get how much the upscaler sharpens, from 0 to 1. */
  float getUpscaleSharpness() const { return upscaleSharpness; }

  /** @brief Whether the scene can be drawn at another size than the window's. */
  bool isRenderScaleSupported() const { return swapchain.supportsScaling(); }

  /**
   * @brief Get the extent the scene is drawn in (the swap chain's times the render scale).
   * @return The extent, in pixels.
   */
  vk::Extent2D const &getRenderExtent() const { return swapchain.getRenderExtent(); }

  /**
   * @brief Choose the size of the sun's shadow maps (one for each frame in flight); it takes effect at the start of the next frame. A bigger map is sharper, and takes
   * the size squared times 4 bytes of GPU memory (64 MB at 4096) for each frame in flight. Not used while the shadows are traced.
   * @param size The width and height, in texels; 512 to 8192.
   */
  void setShadowMapSize(uint32_t size) { pendingShadowMapSize = std::clamp(size, 512u, 8192u); }

  /** @brief Get the size of the shadow maps (as it was last changed; the maps are made at the start of the next frame). */
  uint32_t getShadowMapSize() const { return pendingShadowMapSize ? *pendingShadowMapSize : shadowMapSize; }

  /**
   * @brief Choose how many texels along a stretched pixel footprint the textures are filtered with (anisotropic filtering), for the world's tiles and the models'
   * pictures; it takes effect at the start of the next frame.
   * @param level 1 for none (trilinear), up to the GPU's limit (16 at most is used).
   */
  void setAnisotropy(float level) { pendingAnisotropy = level; }

  /** @brief Get the anisotropic filtering level that is, or is about to be, in use. */
  float getAnisotropy() const { return pendingAnisotropy ? *pendingAnisotropy : anisotropy; }

  /**
   * @brief Check whether the GPU can trace rays (see Device::supportsRayTracing()), so that setRayTracing() has an effect.
   * @return True if it can.
   */
  bool isRayTracingAvailable() const { return rayTracing != nullptr; }

  /**
   * @brief Choose what rays are used for. The shaders that trace them are loaded (the pipelines are made again, at the start of the next frame) while any of
   * it is on, and the plain ones otherwise. Without ray tracing in the GPU nothing is on, whatever is asked for.
   * @param options What to do.
   */
  void setRayTracing(RayTracingOptions const &options);

  /**
   * @brief Whether the frame being drawn (or the next one) traces the reflections of the water: the option is on, the GPU can, and the shaders that do are loaded. When it does,
   * the water's reflections are not drawn as pictures.
   */
  bool isTracingReflections() const { return rayOptions.reflections && rayTracing && usingRayTracingShaders; }

  /**
   * @brief Whether the frame being drawn (or the next one) traces the shadows of the lamps: the option is on, the GPU can, the shaders that do are loaded, and there
   * are lamps.
   */
  bool isTracingLightShadows() const { return rayOptions.lightShadows && rayTracing && usingRayTracingShaders && !pointLights.empty(); }

  /**
   * @brief Get how far from the camera the faces of the world are put in the acceleration structure for what rays other than the sun's find there (0: none): as far as the
   * reflections reach, and as far as the lamps' shadows.
   * @return The distance, in blocks.
   */
  float getTracedSurfaceDistance() const {
    return std::max(isTracingReflections() ? rayOptions.reflectionDistance : 0.0f, isTracingLightShadows() ? LAMP_SHADOW_REACH : 0.0f);
  }

  /**
   * @brief Say that the world gives no meshes for the rays' structures in the next frame, because they are the ones of the last frame (World::isTracedSetKept()):
   * the structures keep the list they have. Only the reflections' and the lamps' meshes can be kept (the sun's shadows' casters change with the sun and the camera).
   * @param kept True to keep.
   */
  void setTracedSetKept(bool kept) { tracedSetKept = kept; }

  /**
   * @brief Give the meshes of the next frame that rays are traced against and that are not in the draw list (the chunks the GPU draws on its own: World::appendDrawItems()).
   * @param items The list; it has to stay as it is until render() has returned.
   */
  void setRayItems(std::vector<RayItem> const *items) { rayItems = items; }

  /**
   * @brief Set the threads that the work on the frame's meshes for the rays' structures may be spread over (see RayTracing::setWorkers()).
   * @param pool The pool, or nothing.
   */
  void setWorkers(ThreadPool *pool) {
    if (rayTracing) {
      rayTracing->setWorkers(pool);
    }
  }

  /** @brief Whether the last frame's structures were made from a list of meshes the world gave in that frame (so that a world that kept it can say it is held). */
  bool wasTracedSetBuilt() const { return tracedSetBuilt; }

  /** @brief For the list the last frame made (wasTracedSetBuilt()): the squared distance from getTracedListEye() of the farthest mesh it kept, infinity when it left none out (see RayTracing::getListReach2()). */
  float getTracedListReach2() const { return rayTracing ? rayTracing->getListReach2() : std::numeric_limits<float>::infinity(); }

  /** @brief The eye the list the last frame made was made for. */
  glm::vec3 getTracedListEye() const { return rayTracing ? rayTracing->getListEye() : glm::vec3(0.0f); }

  /** @brief Whether the last frame was told to keep a list of meshes and had none (the world has to give it again). */
  bool wasTracedSetLacking() const { return tracedSetLacking; }

  /**
   * @brief Get what the lists of the world's meshes that rays hit depend on, besides where the camera is and the meshes: the faces they are in the structures for.
   * @return A number that is the same while the same rays are traced.
   */
  uint32_t getTracedSetConfig() const { return (isTracingReflections() ? 1u : 0u) | (isTracingLightShadows() ? 2u : 0u); }

  /**
   * @brief Get what rays are used for.
   * @return The options, as they are kept (what the GPU can't do is off).
   */
  RayTracingOptions const &getRayTracing() const { return rayOptions; }

  /**
   * @brief Create a mesh in this renderer's mesh pool, uploading its geometry to the GPU.
   * @param data The mesh geometry.
   * @return The mesh. It must not outlive the renderer.
   */
  std::shared_ptr<Mesh> createMesh(MeshData const &data);

  /**
   * @brief Upload a glTF model (see loadGltf()) to the GPU, to be drawn with drawModel().
   * @param data The model.
   * @return The model. The renderer keeps it for as long as it lives, so it must not be used after the renderer is gone.
   * @throws std::runtime_error If it cannot be made (for one thing, there are too many materials in the models: ModelRenderer::MAX_PARTS).
   */
  std::shared_ptr<Model const> createModel(ModelData const &data) { return modelRenderer.createModel(data); }

  /**
   * @brief Add a copy of a model to the next frame (immediate mode, like the debug lines: it is forgotten once that frame is rendered,
   * so add it again every frame). It is drawn lit like the world, casts a shadow and is seen in the water.
   * @param model The model (from createModel()).
   * @param transform Where it is: its own space (Z up, in blocks) to the world's. A move, a turn and an even scale.
   */
  void drawModel(Model const &model, glm::mat4 const &transform) { modelRenderer.add(model, transform); }

  /**
   * @brief Light the world from a point in the next frame (like drawModel(), once a frame for as long as the lamp is there). When more than MAX_POINT_LIGHTS are given
   * the ones nearest to the camera shine.
   * @param light The lamp.
   */
  void addPointLight(PointLight const &light) { pointLights.push_back(light); }

  /**
   * @brief Let smoke, steam or sparks out of a point in the next frame (like addPointLight(), once a frame for as long as the emitter is there, or still has particles in
   * the air). Nothing is simulated: where the particles are follows from the emitter's times and the clock (Clouds::time), see particles.slang. When more than
   * MAX_PARTICLE_EMITTERS are given the ones nearest to the camera are drawn.
   * @param emitter The emitter.
   */
  void addEmitter(ParticleEmitter const &emitter) { emitters.push_back(emitter); }

  /**
   * @brief Get the pool all meshes drawn by this renderer live in.
   * @return The pool; meshes are created in it (see Mesh) and must not outlive the renderer.
   */
  MeshPool &getMeshPool() { return meshPool; }

  /**
   * @brief Set how the scene is lit; takes effect from the next frame.
   * @param newLighting The sun, ambient light and sky color.
   */
  void setLighting(Lighting const &newLighting);

  /**
   * @brief Get how the scene is currently lit.
   * @return The lighting.
   */
  Lighting const &getLighting() const { return lighting; }

  /**
   * @brief Set how the far edge of the world fades into the sky (the sky color is the lighting's); takes effect from
   * the next frame.
   * @param newFog The fade.
   */
  void setFog(Fog const &newFog) { fog = newFog; }

  /**
   * @brief Set how the chunks dissolve into the far terrain at the edge of the loaded world (the items that have DRAW_MAIN_FADE
   * are the ones that do; this is how far along a fragment is).
   * @param newFade The fade.
   */
  void setChunkFade(ChunkFade const &newFade) { chunkFade = newFade; }

  /**
   * @brief Get how the far edge fades.
   * @return The fog.
   */
  Fog const &getFog() const { return fog; }

  /**
   * @brief Set the clouds; takes effect from the next frame.
   * @param newClouds The clouds.
   */
  void setClouds(Clouds const &newClouds) { clouds = newClouds; }

  /**
   * @brief Set the weather: the fronts, which the clouds thicken under and the rain and the snow fall from.
   * @param newWeather The weather.
   */
  void setWeather(Weather const &newWeather) { weather = newWeather; }

  /**
   * @brief Get the clouds as they are set.
   * @return The clouds.
   */
  Clouds const &getClouds() const { return clouds; }

  /**
   * @brief Set the sky (its horizon, the moon, the stars); takes effect from the next frame. The color overhead and the
   * sun are the lighting's.
   * @param newSky The sky.
   */
  void setSky(Sky const &newSky);

  /**
   * @brief Get the sky as it is set.
   * @return The sky.
   */
  Sky const &getSky() const { return sky; }

  /**
   * @brief Set the air (haze, mist and shafts of light); takes effect from the next frame.
   * @param newAtmosphere The atmosphere.
   */
  void setAtmosphere(Atmosphere const &newAtmosphere) { atmosphere = newAtmosphere; }

  /**
   * @brief Get the atmosphere.
   * @return The atmosphere.
   */
  Atmosphere const &getAtmosphere() const { return atmosphere; }

  /**
   * @brief Set how the water looks; takes effect from the next frame. A new size for the reflections' pictures makes them
   * again at the end of the next frame, like a resize of the window does.
   * @param newWater The water.
   */
  void setWater(Water const &newWater) {
    water = newWater;
    if (std::abs(std::clamp(water.resolution, 0.25f, 1.0f) - mirrorScale) > 1e-3f) {
      framebufferResized = true;
    }
  }

  /**
   * @brief Get how the water looks.
   * @return The water.
   */
  Water const &getWater() const { return water; }

  /**
   * @brief Add a line to draw in the next frame (immediate mode: lines are forgotten once that frame is
   * rendered, so submit them again every frame). One pixel wide, unlit, drawn on top of the scene.
   * @param from One end, in world coordinates.
   * @param to The other end.
   * @param color The color, in linear RGB.
   */
  void addDebugLine(glm::vec3 const &from, glm::vec3 const &to, glm::vec3 const &color) {
    debugVertices.push_back({from, color});
    debugVertices.push_back({to, color});
  }

  /**
   * @brief Forget the debug lines and the models that were added for a frame that is not going to be rendered (a minimized window has no
   * picture to draw, but what draws the lines and the models still runs, and they would pile up).
   */
  void discardPending() {
    debugVertices.clear();
    modelRenderer.clear();
  }

  /**
   * @brief Choose whether debug lines are hidden by the scene in front of them (the default) or always drawn.
   * @param depthTested True to hide them behind what is nearer to the camera.
   */
  void setDebugLineDepthTest(bool depthTested) { debugLineDepthTest = depthTested; }

  /**
   * @brief Render and present one frame.
   * @param drawList What to draw. It is only read during the call (the GPU's copy of it is the indirect and
   * instance buffers built from it), so the caller can clear and refill the same vector every frame.
   * @param view The camera's view matrix.
   * @param proj The camera's projection matrix.
   * @param shadow How the sun's shadow map is set up. If it isn't enabled, the shadow pass draws nothing and
   * nothing is in shadow.
   * @param mirrors The reflections to draw before the scene: for each of its views, the draw items with that bit set in
   * DrawItem::mirrors are drawn as the mirrored camera sees them, and the water at that height shows the picture. The
   * chunk-detail center and radius in it are only for whoever built the draw list.
   */
  void render(std::vector<DrawItem> const &drawList, glm::mat4 const &view, glm::mat4 const &proj,
              SunShadow const &shadow, MirrorCulling const &mirrors = MirrorCulling{});

  /**
   * @brief Choose how finished frames are shown; the swap chain is recreated at the end of the frame.
   * @param mode The present mode (see Swapchain::setPreferredPresentMode()); one the surface doesn't support is
   * replaced by mailbox or FIFO.
   */
  void setPresentMode(vk::PresentModeKHR mode) {
    swapchain.setPreferredPresentMode(mode);
    framebufferResized = true;
  }

  /**
   * @brief Get the present mode in use.
   * @return The mode.
   */
  vk::PresentModeKHR getPresentMode() const { return swapchain.getPresentMode(); }

  /**
   * @brief Get the present modes the display surface supports.
   * @return The modes.
   */
  std::vector<vk::PresentModeKHR> const &getSupportedPresentModes() const {
    return swapchain.getAvailablePresentModes();
  }

  /**
   * @brief Choose which faces the shadow pass skips. A face turned away from the sun can't be what the shadow map's
   * nearest depth comes from (the face in front of it is), so skipping those halves the shadow pass's triangles and
   * leaves the shadows as they were. Which of front and back that is depends on how the shadow map is drawn (it is
   * not flipped like the scene), so it can be switched to see the difference.
   * @param mode None (every face is drawn), Front (faces turned away from the sun are skipped: the default) or Back.
   */
  void setShadowCullMode(vk::CullModeFlagBits mode) { shadowCullMode = mode; }

  /**
   * @brief Get which faces the shadow pass skips.
   * @return The mode.
   */
  vk::CullModeFlagBits getShadowCullMode() const { return shadowCullMode; }

  /**
   * @brief Choose whether and how the scene is shown as triangle outlines, to see how the meshes are made up: the
   * triangles the chunk mesher produced (with its merged quads) and everything else that is drawn. Ignored if the GPU
   * can't draw lines for triangles (see isWireframeSupported()).
   * @param mode Off, outlines over the scene, or outlines only.
   */
  void setWireframeMode(WireframeMode mode) { wireframeMode = mode; }

  /**
   * @brief Get the wireframe debug view's mode.
   * @return The mode that was set (which has no effect if the GPU can't do it).
   */
  WireframeMode getWireframeMode() const { return wireframeMode; }

  /**
   * @brief Check whether the wireframe debug view can be used on this GPU.
   * @return True if it can.
   */
  bool isWireframeSupported() const { return pipeline.hasWireframe(); }

  /**
   * @brief Get how many frames can be in flight (recorded and waiting for or being drawn by the GPU) at once.
   * @return The number of frames.
   */
  uint32_t getFramesInFlight() const;

  /**
   * @brief Set a function that records 2D drawing (e.g. a debug GUI) on top of the finished scene.
   *
   * It is called in its own rendering pass that draws straight onto the resolved swap chain image
   * (single sample, no depth attachment).
   * @param overlayFunction Receives the frame's command buffer. Pass nullptr to remove the overlay.
   */
  void setOverlay(std::function<void(vk::CommandBuffer)> overlayFunction) { overlay = std::move(overlayFunction); }

  /**
   * @brief Save the picture of the next frame in a PNG file: a way to look at the game when nobody can watch it (it works with the window hidden, see
   * EngineConfig::windowVisible). It waits for the GPU, so it is for pictures, not for frames that count.
   * @param path The file.
   * @param withOverlay Whether the menus and windows are in the picture (not by default).
   */
  void requestScreenshot(std::filesystem::path path, bool withOverlay = false) { screenshotRequest = ScreenshotRequest{std::move(path), withOverlay}; }

  /** @brief Whether a picture was asked for and is not saved yet. */
  bool isScreenshotPending() const { return screenshotRequest.has_value(); }

  /**
   * @brief Tell the renderer the framebuffer was resized, so the swap chain is recreated.
   */
  void notifyResized() { framebufferResized = true; }

  /**
   * @brief Get the extent of the swap chain images.
   * @return The extent, in pixels.
   */
  vk::Extent2D const &getExtent() const { return swapchain.getExtent(); }

  /**
   * @brief Get the format the overlay (the GUI) renders into: the SDR swap chain format in every mode (in the HDR mode it is drawn into a picture of its own, which the
   * output pass puts over the scene).
   * @return The color format.
   */
  vk::Format getColorFormat() const { return swapchain.getUiFormat(); }

  /**
   * @brief Ask for the HDR output mode: the scene is drawn in linear light in a 16-bit float picture and presented as scRGB (1.0 is 80 nits), so that the sun's glint,
   * lamps and the like go above white as far as the monitor can show them. It is used only where it can be (isHdrAvailable()): the surface lists the format, the shaders
   * are there, and the monitor is in HDR mode; otherwise the picture stays SDR, exactly as it is without this. Applied between frames, with the device idle.
   * @param enabled True for HDR.
   */
  void setHdrRequested(bool enabled) { hdrRequested = enabled; }

  /** @brief Whether the HDR mode was asked for (isHdrActive() says whether it runs). */
  bool isHdrRequested() const { return hdrRequested; }

  /** @brief Whether the picture is presented as HDR right now. */
  bool isHdrActive() const { return swapchain.isHdr(); }

  /** @brief Whether the surface offers what the HDR mode needs (a float scRGB format); it says nothing about the monitor (getHdrDisplay()). */
  bool isHdrSurfaceSupported() const { return swapchain.isHdrSupported(); }

  /**
   * @brief What the system said about HDR on the monitor the window is on, when it was last asked (only while the mode is asked for: see Renderer::applyPendingChanges()).
   * @return The answer; `known` is false where it can't be asked.
   */
  HdrDisplayInfo const &getHdrDisplay() const { return hdrDisplay; }

  /**
   * @brief Why the HDR mode is not running although it was asked for, in a few words (empty when it is running or not asked for).
   * @return The reason.
   */
  std::string getHdrProblem() const;

  /**
   * @brief Set how bright white is, in nits (cd/m2) in the HDR mode; the menus and everything that is not a highlight sit there. 0 takes what the system's "SDR content
   * brightness" says, so that the game is as bright as the rest of the desktop.
   * @param nits 0, or from 80 to 1000.
   */
  void setHdrPaperWhite(float nits) { hdrPaperWhiteSetting = nits <= 0.0f ? 0.0f : std::clamp(nits, 80.0f, 1000.0f); }

  /** @brief Get the paper white that was asked for (0: the system's). */
  float getHdrPaperWhite() const { return hdrPaperWhiteSetting; }

  /**
   * @brief Set the brightest the highlights may get, in nits, in the HDR mode. 0 takes what the monitor reports.
   * @param nits 0, or from 200 to 10000.
   */
  void setHdrPeak(float nits) { hdrPeakSetting = nits <= 0.0f ? 0.0f : std::clamp(nits, 200.0f, 10000.0f); }

  /** @brief Get the peak that was asked for (0: the monitor's). */
  float getHdrPeak() const { return hdrPeakSetting; }

  /**
   * @brief Set how much of the room above paper white is used in the HDR mode, by the lights (the sun's disc and its glint on the water, the moon, the stars, the lamps and what
   * glows) and by every other highlight. 0 is the SDR picture, 1 takes all the monitor's headroom.
   * @param share 0 to 1.
   */
  void setHdrHighlights(float share) { hdrHighlights = std::clamp(share, 0.0f, 1.0f); }

  /** @brief Get that share. */
  float getHdrHighlights() const { return hdrHighlights; }

  /**
   * @brief The paper white in use, in nits: the setting, else the brighter of the system's SDR white and 203 (the level that HDR video and graphics are mastered
   * to put white at, BT.2408). Windows' own SDR brightness starts at 80, which is the dimmest it goes and dim for a game: the picture that was one step of the
   * way there (white at 80 nits, nothing above it) read as darker than the SDR mode that Windows itself brightens.
   */
  float getHdrPaperWhiteNits() const {
    return hdrPaperWhiteSetting > 0.0f ? hdrPaperWhiteSetting : std::max(hdrDisplay.sdrWhiteNits, 203.0f);
  }

  /** @brief The peak in use, in nits: the setting, else what the monitor reported, else 1000; never under the paper white. */
  float getHdrPeakNits() const {
    float const peak = hdrPeakSetting > 0.0f ? hdrPeakSetting : (hdrDisplay.peakNits > 0.0f ? hdrDisplay.peakNits : 1000.0f);
    return std::max(peak, getHdrPaperWhiteNits());
  }

  /**
   * @brief The room above white that the picture uses in the HDR mode, as a multiple of white: the monitor's peak over paper white, less as far as the player's Highlights
   * asks (1 + (that - 1) * share). Everything above white is worked out against it (the lights' gain, the ceiling, the output pass's roll-off), so with the share at 0 the picture is
   * the SDR one.
   */
  float getHdrHeadroom() const {
    float const room = std::max(getHdrPeakNits() / getHdrPaperWhiteNits(), 1.0f) - 1.0f;
    return 1.0f + room * hdrHighlights;
  }

  /**
   * @brief Get the number of swap chain images.
   * @return The image count.
   */
  uint32_t getImageCount() const { return static_cast<uint32_t>(swapchain.getImages().size()); }

  /**
   * @brief Get what the camera saw a few frames ago, as a coarse picture of how far away the surfaces were, for skipping
   * what is hidden behind them. It is refreshed each frame as the GPU finishes them.
   * @return The picture; it has nothing in it (isValid() is false) until a frame has finished, or on a GPU that
   * can't make it.
   */
  OcclusionBuffer const &getOcclusion() const { return occlusion; }

  /**
   * @brief Get what the sun's shadow map held a few frames ago, as a coarse picture of how far the nearest surface was
   * along the sun's rays, for skipping what is hidden from the sun (such a chunk adds nothing to the shadow map).
   * @return The picture; it has nothing in it until a frame with shadows has finished.
   */
  OcclusionBuffer const &getShadowOcclusion() const { return shadowOcclusion; }

  /**
   * @brief Get the GPU's culling and drawing of the chunks' opaque meshes (the world fills its table; see World::setGpuDraws()).
   * @return The object.
   */
  GpuDraws &getGpuDraws() { return gpuDraws; }

  /**
   * @brief Whether the frame being built can have the GPU draw the chunks' opaque meshes: not while ray tracing needs them (the structures are made
   * from the draw list), nor in the wireframe views, which draw the batches of the CPU again.
   * @return True if it can.
   */
  bool canDrawOnGpu() const { return gpuDraws.isSupported() && wireframeMode == WireframeMode::Off; }

  /**
   * @brief Get how far from the camera the chunks that cast the sun's shadows are put in the acceleration structure, when the shadows are traced (0: they are not asked
   * for). The CPU still has to give the structure what the GPU draws on its own (see DrawItem::rayOnly).
   * @return The distance, in blocks (with the margin a chunk's box needs).
   */
  float getRayShadowReach() const;

  /**
   * @brief Whether the shadow map is not drawn (the shadows are traced and the shaders that trace them are loaded), so that nothing has to make what goes into it.
   * @return True if it is not drawn.
   */
  bool isShadowMapUnused() const { return rayOptions.shadows && rayTracing && usingRayTracingShaders; }

  /**
   * @brief Get what the GPU's culling counted in a recent frame (see GpuDraws), zero when it has not made one.
   * @return The counts.
   */
  GpuDrawStats const &getGpuDrawStats() const { return gpuDrawStats; }

  /**
   * @brief Get what was measured about the most recent frame.
   * @return The statistics.
   */
  RenderStats const &getStats() const { return stats; }

private:
  struct FrameData {
    vk::raii::CommandBuffer commandBuffer = nullptr;
    vk::raii::Semaphore presentCompleteSemaphore = nullptr;
    vk::raii::Fence inFlightFence = nullptr;
    // This frame's draw commands and per-draw data, written by the CPU each frame; they grow on demand.
    Buffer indirectBuffer;
    Buffer instanceBuffer;
    uint32_t drawCapacity = 0;
    // This frame's debug line vertices (two per line), and how many the buffer has room for.
    Buffer debugBuffer;
    uint32_t debugCapacity = 0;
    uint32_t debugVertexCount = 0;
    // True while this slot has submitted timestamp queries whose results have not been read yet.
    bool timestampsPending = false;
  };

  Window const &window;
  Context const &context;
  Device const &device;
  uint32_t shadowMapSize;

  // Declared in creation order: C++ destroys members in reverse declaration order, and that reverse
  // order must match the dependency chain (the materials, whose descriptor sets were allocated from the
  // descriptor pool, before that pool, before the pipeline and swap chain).
  Swapchain swapchain;
  Pipeline pipeline;
  ModelRenderer modelRenderer; // glTF models, with pipelines of their own
  CloudMap cloudMap; // the blocky clouds' pattern, baked once a frame for the scene's shaders to read
  AirMap airMap;     // how much of the air the sun lights, worked out once a frame for the shafts of light
  SkyMap skyMap;     // the sky's colors in every direction, baked once a frame for the surfaces that mirror it
  MirrorMap mirrorMap; // the pictures of the reflections of the water
  MeshPool meshPool;
  GpuDraws gpuDraws; // culls the chunks' opaque meshes and makes their draw commands, on the GPU
  std::unique_ptr<RayTracing> rayTracing; // the acceleration structures that rays are traced against; none if the GPU can't
  OcclusionReducer occlusionReducer; // shrinks each frame's depth for occlusion culling; see getOcclusion()
  OcclusionReducer shadowReducer;    // and each frame's shadow map, see getShadowOcclusion()
  OcclusionBuffer occlusion;
  OcclusionBuffer shadowOcclusion;
  std::vector<float> occlusionScratch;
  glm::mat4 occlusionViewProjection{1.0f};
  std::vector<float> shadowOcclusionScratch;
  glm::mat4 shadowOcclusionViewProjection{1.0f};
  GpuDrawStats gpuDrawStats; // what the GPU's culling counted, as of a frame or two ago
  glm::mat4 frameViewProjection{1.0f}; // the camera of the frame being drawn
  glm::mat4 frameProjection{1.0f};
  vk::raii::DescriptorPool descriptorPool = nullptr;
  std::vector<std::shared_ptr<Material>> materials; // every material made, so that draw items can point at them
  std::vector<ShadowMap> shadowMaps; // one per frame in flight, so frames never share one
  std::vector<Buffer> globalUniformBuffers;
  std::vector<vk::raii::DescriptorSet> globalDescriptorSets;
  // The same for each mirror of each frame slot (frame * MAX_MIRRORS + mirror): a reflection is drawn from where the
  // mirrored camera is, so it has uniforms of its own.
  std::vector<Buffer> mirrorUniformBuffers;
  std::vector<vk::raii::DescriptorSet> mirrorDescriptorSets;
  MirrorCulling mirrorViews; // the reflections of the frame being drawn
  float mirrorScale = 0.5f;  // how big their pictures are, compared with the screen's, as they were last made
  std::vector<vk::raii::Semaphore> renderFinishedSemaphores;
  std::vector<FrameData> frames;
  vk::raii::QueryPool timestampQueryPool = nullptr;
  uint64_t lastGpuEnd = 0; // the timestamp at which the last frame read back finished on the GPU
  bool haveGpuEnd = false;
  bool timestampsSupported = false;
  float timestampPeriodMs = 0.0f;
  uint64_t timestampMask = 0;
  uint32_t maxDrawIndirectCount = 1;
  Lighting lighting;
  vk::CullModeFlagBits shadowCullMode = vk::CullModeFlagBits::eFront;
  WireframeMode wireframeMode = WireframeMode::Off;
  Fog fog;
  ChunkFade chunkFade;
  Clouds clouds;
  Weather weather;
  Sky sky;
  Water water;
  Atmosphere atmosphere;
  glm::vec3 moonDirection = glm::normalize(Sky{}.moonDirection); // sky.moonDirection, normalized
  glm::vec3 eyePosition{0.0f}; // where the camera was in the frame being drawn
  Buffer cloudVertexBuffer;    // the cloud sheets' corners, and the indices to draw each sheet on its own
  Buffer cloudIndexBuffer;
  glm::vec3 sunDirection = glm::normalize(Lighting{}.sunDirection); // lighting.sunDirection, normalized
  // The draw items of a frame that share a material and pool page are drawn with one indirect draw call.
  struct Batch {
    Material const *material;
    uint32_t page;
    // Where the batch's draw commands start in the frame's indirect buffer, and how many there are.
    uint32_t firstCommand;
    uint32_t commandCount;
    // The backdrop layer, for batches of the backdrop; the depth bucket (DrawItem::depthBucket), for those of the main pass.
    uint32_t layer = 0;
  };
  std::vector<Batch> batches;
  // The same for the shadow pass, where the material doesn't matter: its batches are per page only.
  std::vector<Batch> shadowBatches;
  // And for the translucent items, which are drawn after the opaque ones with the translucent pipeline.
  std::vector<Batch> translucentBatches;
  // And for the backdrop, which is drawn before everything, a layer at a time.
  std::vector<Batch> backdropBatches;
  // And for each reflection: the opaque items, the translucent ones and the backdrop, drawn like the main pass's.
  struct MirrorBatches {
    std::vector<Batch> opaque;
    std::vector<Batch> translucent;
    std::vector<Batch> backdrop;
  };
  std::array<MirrorBatches, MAX_MIRRORS> mirrorBatches;
  // Where each draw item of the frame went: its slot in the instance buffer, and its batch in each pass.
  struct ItemPlacement {
    uint32_t slot;
    uint32_t mainBatch;
    uint32_t translucentBatch;
    uint32_t shadowBatch;
    uint32_t backdropBatch;
    // The batch in each mirror it is in (NO_BATCH for the others): which list it is in depends on what the item is.
    std::array<uint32_t, MAX_MIRRORS> mirrorBatch;
  };
  std::vector<ItemPlacement> placements; // scratch, reused every frame
  std::vector<std::pair<float, uint32_t>> sortScratch; // scratch for sorting the see-through items, reused every frame
  SunShadow sunShadow;
  std::vector<DebugLineVertex> debugVertices; // lines added since the last frame was rendered
  bool debugLineDepthTest = true;
  RenderStats stats;
  bool terrainPbr = true;
  float plantSway = 1.0f;
  std::array<uint32_t, 4> swayTiles{};
  float lampGlow = 1.0f;
  float particleAmount = 1.0f;
  RayTracingOptions rayOptions;
  bool usingRayTracingShaders = false; // which variant of the shaders the pipelines were made from
  bool pipelinesStale = false;         // they are made again at the start of the next frame
  uint32_t msaaRequest = 0;                     // the most samples asked for; what the device is limited to is this, or 2 with a temporal upscaler
  std::optional<uint32_t> appliedMsaaLimit;     // the limit the device was last given
  std::optional<uint32_t> pendingShadowMapSize;
  std::optional<float> pendingAnisotropy;
  std::optional<float> pendingRenderScale;
  std::unique_ptr<Upscaler> upscaler; // the spatial upscaler (FSR 1) and the temporal one
  // The HDR output mode (see setHdrRequested()).
  std::unique_ptr<HdrOutput> hdrOutput;
  bool hdrRequested = false;
  float hdrPaperWhiteSetting = 0.0f;
  float hdrPeakSetting = 0.0f;
  float hdrHighlights = 1.0f;
  HdrDisplayInfo hdrDisplay;
  std::chrono::steady_clock::time_point hdrDisplayChecked{};
  bool screenshotWasHdr = false;       // the picture in the buffer is 16-bit floats (scRGB)
  float screenshotPaperScale = 1.0f;   // and what paper white was then, in units of 80 nits
  // DLSS (UpscaleMode::Dlss): started the first time it is chosen (with the device idle), since it loads NVIDIA's library and makes a log folder.
  std::unique_ptr<Dlss> dlss;
  bool dlssLibraryPresent = false;
  bool dlssFailed = false;
  int dlssPresetRequest = 5; // (the convolutional network: the transformer one costs a laptop GPU several times as much, see Settings > Graphics > DLSS model)
  std::string dlssProblem;
  // XeSS (UpscaleMode::Xess): started the first time it is chosen.
  std::unique_ptr<Xess> xess;
  bool xessLibraryPresent = false;
  bool xessFailed = false;
  std::string xessProblem;
  // FSR 3 (UpscaleMode::Fsr3): started the first time it is chosen.
  std::unique_ptr<Fsr3> fsr3;
  bool fsr3LibraryPresent = false;
  bool fsr3Failed = false;
  std::string fsr3Problem;
  // The temporal upscaler (UpscaleMode::Taau): the jitter of the frame being drawn, and what the last frame was drawn from, for the motion vectors.
  bool temporalFrame = false;
  uint32_t jitterIndex = 0;
  glm::vec2 jitterPixels{0.0f};
  glm::vec2 jitterNdc{0.0f};
  glm::mat4 jitteredProjection{1.0f};
  glm::mat4 frameView{1.0f};
  glm::mat4 previousViewProjection{1.0f};
  glm::vec3 previousEye{0.0f};
  bool previousViewValid = false;
  bool temporalReset = false;
  UpscaleMode upscaleMode = UpscaleMode::Bilinear;
  float upscaleSharpness = 0.8f;
  float anisotropy = 16.0f;
  bool tracedShadows = false;          // whether the frame being drawn traces the sun's shadows
  bool tracedReflections = false;      // and the reflections of the water
  bool tracedLightShadows = false;     // and the shadows of the lamps
  bool tracedSetKept = false;          // the world gives no meshes for the structures in the frame being drawn: they are the last frame's (see setTracedSetKept())
  std::vector<RayItem> const *rayItems = nullptr; // the meshes of the frame that are only for the structures (see setRayItems())
  bool tracedSetBuilt = false;
  bool tracedSetLacking = false;
  bool lampsActive = false;            // whether the frame has lamps: the pipelines with the lamps' code in are the ones drawn with (see Pipeline::getPipeline())
  std::vector<PointLight> pointLights; // the lamps given for the next frame (see addPointLight())
  std::vector<PointLight> frameLights; // the ones that shine in the frame being drawn: the nearest MAX_POINT_LIGHTS of them
  std::vector<ParticleEmitter> emitters;      // the emitters given for the next frame (see addEmitter())
  std::vector<ParticleEmitter> frameEmitters; // the ones drawn in the frame being drawn: the nearest MAX_PARTICLE_EMITTERS of them within reach
  uint64_t frameCounter = 0;
  std::filesystem::path shaderDirectory;
  std::function<void(vk::CommandBuffer)> overlay;
  struct ScreenshotRequest {
    std::filesystem::path path;
    bool withOverlay;
  };
  std::optional<ScreenshotRequest> screenshotRequest;
  Buffer screenshotBuffer;
  bool screenshotRecorded = false; // the copy into screenshotBuffer is in this frame's commands: it is saved once the frame is done
  uint32_t frameIndex = 0;
  bool framebufferResized = false;

  void recordScreenshot(vk::raii::CommandBuffer const &commandBuffer, uint32_t imageIndex);
  void saveScreenshot();
  void createDescriptorPool();
  void createGlobalUniforms();
  void createSyncObjects();
  void recreateSwapchain();
  void createTimestampQueries();
  void readGpuTime(FrameData &frame);
  void buildDraws(FrameData &frame, std::vector<DrawItem> const &drawList);
  void uploadDebugLines(FrameData &frame);
  void recordShadowPass(FrameData const &frame);
  void recordUnusedShadowMap(FrameData const &frame);
  void rebuildPipelines();
  void createUpscaler();
  void applyPendingChanges();
  void updateShadowDescriptors();
  void recordBatch(FrameData const &frame, Batch const &batch, Material const *&boundMaterial);
  void recordBatches(FrameData const &frame, std::vector<Batch> const &list);
  void recordMainBatches(FrameData const &frame);
  void recordBackdrop(FrameData const &frame, std::vector<Batch> const &list, vk::Rect2D area);
  void recordPrecipitation(FrameData const &frame);
  void recordLampGlow(FrameData const &frame);
  void recordParticles(FrameData const &frame);
  void recordClouds(FrameData const &frame, float eyeHeight);
  void recordSky(FrameData const &frame);
  void recordMirrors(FrameData const &frame);
  void createClouds();
  void createMirrorTargets();
  void recordCommandBuffer(FrameData &frame, uint32_t imageIndex, std::vector<DrawItem> const &drawList);
};
