#include "WorldWindow.hpp"

#include <utility>

#include <imgui.h>

#include "Engine/Chunk.hpp"

WorldWindow::WorldWindow(Engine &engine, uint32_t const &seed, std::function<void(int)> onViewDistanceChanged)
    : engine(engine), seed(seed), onViewDistanceChanged(std::move(onViewDistanceChanged)) {}

void WorldWindow::drawGui() {
  // Under the Save / Load window, in the top right corner the first time; after that it is the user's to move.
  ImGuiViewport const *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 10.0f, viewport->WorkPos.y + 560.0f),
                          ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
  ImGui::SetNextWindowBgAlpha(0.65f);
  if (ImGui::Begin("World")) {
    ChunkStreamer &streamer = engine.getStreamer();
    ImGui::Text("Seed %u (infinite, generated as you go)", seed);

    int radius = streamer.getViewRadius();
    if (ImGui::SliderInt("View distance", &radius, 4, ChunkStreamer::MAX_VIEW_RADIUS, "%d chunks")) {
      onViewDistanceChanged(radius);
    }
    ImGui::Text("= %d blocks in every direction", radius * CHUNK_SIZE);

    // The sun only casts shadows this far from what the camera looks at: closer means sharper shadows and much less
    // GPU work when a lot of world is loaded.
    float shadowDistance = engine.getShadowDistance();
    if (ImGui::SliderFloat("Shadow distance", &shadowDistance, 0.0f, 2048.0f, shadowDistance > 0.0f ? "%.0f blocks" : "unlimited")) {
      engine.setShadowDistance(shadowDistance);
    }

    // Chunks nothing can be seen into from the camera (closed-off caves, the rock under a hill) are not drawn.
    World &world = engine.getWorld();
    bool caveCulling = world.isCaveCullingEnabled();
    if (ImGui::Checkbox("Skip chunks that can't be seen (cave culling)", &caveCulling)) {
      world.setCaveCulling(caveCulling);
    }

    // Chunks that a recent frame showed hidden behind nearer ground are not drawn either (a chunk that comes out from behind
    // something can take a few frames to appear).
    bool occlusionCulling = world.isOcclusionCullingEnabled();
    if (ImGui::Checkbox("Skip chunks hidden behind the ground (occlusion)", &occlusionCulling)) {
      world.setOcclusionCulling(occlusionCulling);
    }

    // The same for the sun's shadow map: what the sun sees behind nearer ground changes no shadow, so it is left out of the map.
    bool shadowOcclusionCulling = world.isShadowOcclusionCullingEnabled();
    if (ImGui::Checkbox("Leave chunks hidden from the sun out of the shadow map", &shadowOcclusionCulling)) {
      world.setShadowOcclusionCulling(shadowOcclusionCulling);
    }

    // The coarse tiles that cover the land beyond the chunks, out to about 4 km.
    FarTerrain &farTerrain = engine.getFarTerrain();
    bool farEnabled = farTerrain.isEnabled();
    if (ImGui::Checkbox("Far terrain (beyond the chunks)", &farEnabled)) {
      farTerrain.setEnabled(farEnabled);
    }
    if (farEnabled) {
      FarTerrainStats farStats = farTerrain.getStats();
      ImGui::Text("%zu tiles, %zu being built, out to %.0f blocks", farStats.tiles, farStats.building,
                  static_cast<double>(FarTerrain::REACH));
    }

    StreamingStats stats = streamer.getStats();
    ImGui::Text("%zu columns loaded, %zu being generated", stats.loadedColumns, stats.generatingColumns);

    // How much of each frame may go to adding what the worker threads made: less is smoother while moving, more
    // loads faster.
    float budget = engine.getStreamingBudget();
    if (ImGui::SliderFloat("Streaming budget", &budget, 0.5f, 10.0f, "%.1f ms/frame")) {
      engine.setStreamingBudget(budget);
    }
    ImGui::TextDisabled("Lower = smoother frames while chunks load, higher = loads faster");
  }
  ImGui::End();
}
