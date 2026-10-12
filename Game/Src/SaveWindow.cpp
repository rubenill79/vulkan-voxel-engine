#include "SaveWindow.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include <imgui.h>
#include "Engine/Localization.hpp"

namespace {

std::string formatSaveInfo(SaveInfo const &info) {
  char when[32] = "";
  std::tm *local = std::localtime(&info.modified);
  if (local) {
    std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M", local);
  }
  char text[128];
  std::snprintf(text, sizeof(text), "%s   %.1f MB   %s", info.name.c_str(),
                static_cast<double>(info.sizeBytes) / (1024.0 * 1024.0), when);
  return text;
}

} // namespace

SaveWindow::SaveWindow(Engine &engine) : engine(engine) {
  std::strncpy(name.data(), "my world", name.size() - 1);
}

void SaveWindow::refresh() {
  saves = engine.listSaves();
  lastRefresh = ImGui::GetTime();
}

void SaveWindow::drawGui() {
  if (!open) {
    return;
  }
  // Under the menu bar, in the top right corner the first time; after that it is the user's to move.
  ImGuiViewport const *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 10.0f, std::max(viewport->WorkPos.y, ImGui::GetFrameHeight()) + 10.0f),
                          ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
  ImGui::SetNextWindowBgAlpha(0.65f);
  if (ImGui::Begin(trWindow("Save / Load", "saveLoad").c_str(), &open)) {
    // The list of saves is read from disk once a second, not every frame.
    if (ImGui::GetTime() - lastRefresh > 1.0) {
      refresh();
    }

    KeyBindings const &keys = engine.getInput().getBindings();
    ImGui::Text(tr("%s quick save, %s quick load"), keys.describe(Action::QuickSave).c_str(), keys.describe(Action::QuickLoad).c_str());
    ImGui::InputText(tr("Name"), name.data(), name.size());
    if (ImGui::Button(tr("Save"))) {
      engine.requestSave(name.data());
      lastRefresh = -1.0e9; // show the new save in the list
    }

    if (!engine.getSaveStatus().empty()) {
      ImGui::TextWrapped("%s", engine.getSaveStatus().c_str());
    }

    ImGui::SeparatorText(tr("Saves"));
    if (saves.empty()) {
      ImGui::TextDisabled("%s", tr("none yet"));
    }
    for (std::size_t i = 0; i < saves.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Button(tr("Load"))) {
        engine.requestLoad(saves[i].name);
      }
      ImGui::SameLine();
      bool confirming = confirmingDelete == saves[i].name;
      if (ImGui::Button(confirming ? tr("Really?") : tr("Delete"))) {
        if (confirming) {
          engine.deleteSave(saves[i].name);
          confirmingDelete.clear();
          lastRefresh = -1.0e9;
        } else {
          confirmingDelete = saves[i].name;
        }
      }
      ImGui::SameLine();
      // Clicking the text puts the name in the field, to save over it.
      if (ImGui::Selectable(formatSaveInfo(saves[i]).c_str())) {
        std::strncpy(name.data(), saves[i].name.c_str(), name.size() - 1);
        confirmingDelete.clear();
      }
      ImGui::PopID();
    }
  }
  ImGui::End();
}
