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

    StreamingStats stats = streamer.getStats();
    ImGui::Text("%zu columns loaded, %zu being generated", stats.loadedColumns, stats.generatingColumns);
  }
  ImGui::End();
}
