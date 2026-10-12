#include "ObjectivesWindow.hpp"

#include <algorithm>
#include <cfloat>
#include <cstdio>

#include <imgui.h>

#include "Engine/Localization.hpp"

namespace {

// "4 Iron ingot, 2 Gear": a list of items with their counts, by the names the player sees.
std::string describeTerms(std::vector<RecipeTerm> const &terms, std::function<std::string(std::string const &)> const &itemName) {
  std::string text;
  for (RecipeTerm const &term : terms) {
    if (!text.empty()) {
      text += ", ";
    }
    text += std::to_string(term.count) + " " + itemName(term.item);
  }
  return text;
}

} // namespace

void ObjectivesWindow::drawGui() {
  double const now = ImGui::GetTime();
  // A notice for a few seconds when an objective has just been finished (not for the ones a loaded world has already done).
  if (objectives.getFinishedSerial() != noticedSerial) {
    noticedSerial = objectives.getFinishedSerial();
    noticeUntil = now + 7.0;
  }
  if (now < noticeUntil) {
    if (Goal const *last = objectives.getLastFinished()) {
      ImGuiViewport const *viewport = ImGui::GetMainViewport();
      ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + 0.5f * viewport->WorkSize.x, std::max(viewport->WorkPos.y, ImGui::GetFrameHeight()) + 40.0f), ImGuiCond_Always,
                              ImVec2(0.5f, 0.0f));
      ImGui::SetNextWindowBgAlpha(0.85f);
      constexpr ImGuiWindowFlags NOTICE = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
      if (ImGui::Begin("##objectiveNotice", nullptr, NOTICE)) {
        ImGui::Text(tr("Objective done: %s"), tr(last->title.c_str()));
        if (!last->reward.empty()) {
          ImGui::TextDisabled(tr("Added to what you carry: %s"), describeTerms(last->reward, itemName).c_str());
        }
      }
      ImGui::End();
    }
  }

  if (!open) {
    return;
  }
  ImGuiViewport const *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 10.0f, std::max(viewport->WorkPos.y, ImGui::GetFrameHeight()) + 160.0f),
                          ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
  ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_FirstUseEver);
  if (ImGui::Begin(trWindow("Objectives", "objectives").c_str(), &open)) {
    std::vector<Goal> const &goals = objectives.getGoals();
    if (goals.empty()) {
      ImGui::TextWrapped("%s", tr("This world has no objectives (a goals.ini in the content folder gives them)."));
    } else if (Goal const *active = objectives.getActive()) {
      ImGui::SeparatorText(tr(active->title.c_str()));
      ImGui::TextWrapped("%s", tr(active->text.c_str()));
      ImGui::Spacing();
      for (RecipeTerm const &term : active->deliver) {
        uint32_t const have = std::min(objectives.getDelivered(term.item), term.count);
        char overlay[48];
        std::snprintf(overlay, sizeof(overlay), "%u / %u", have, term.count);
        ImGui::TextUnformatted(itemName(term.item).c_str());
        ImGui::SameLine(190.0f);
        ImGui::ProgressBar(static_cast<float>(have) / static_cast<float>(std::max(term.count, 1u)), ImVec2(-FLT_MIN, 0.0f), overlay);
      }
      if (!active->reward.empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped(tr("Reward: %s"), describeTerms(active->reward, itemName).c_str());
      }
      ImGui::Spacing();
      ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
      ImGui::TextWrapped("%s", tr("A depot (Build > Models > Depot) uses up what comes to it and counts it: put one at the end of a belt, or right click it and put items in by hand."));
      ImGui::PopStyleColor();
    } else {
      ImGui::TextWrapped("%s", tr("Every objective is done."));
    }
    if (objectives.getDone() > 0) {
      ImGui::Separator();
      char header[64];
      std::snprintf(header, sizeof(header), tr("Done: %zu of %zu"), objectives.getDone(), goals.size());
      if (ImGui::CollapsingHeader((std::string(header) + "##doneList").c_str())) {
        for (std::size_t i = 0; i < objectives.getDone() && i < goals.size(); ++i) {
          ImGui::BulletText("%s", tr(goals[i].title.c_str()));
        }
      }
    }
  }
  ImGui::End();
}
