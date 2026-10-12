#include "InventoryWindow.hpp"

#include <algorithm>
#include <string>

#include <imgui.h>
#include "Engine/Localization.hpp"

namespace {

// How many an item is given by a click on the testing buttons.
constexpr uint32_t GIVE_COUNT = 10;

} // namespace

std::string InventoryWindow::itemName(uint32_t kind) const {
  return kind < props.getKinds().size() ? std::string(tr(props.getKinds()[kind].name.c_str())) : std::string("?");
}

void InventoryWindow::drawGui() {
  drawInventory();
  drawMachine();
}

void InventoryWindow::drawInventory() {
  if (!showInventory) {
    return;
  }
  // Under the menu bar, at the left the first time; after that it is the player's to move.
  ImGuiViewport const *viewport = ImGui::GetMainViewport();
  // (The first frame has no menu bar yet in the work area: under it anyway.)
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + 10.0f, std::max(viewport->WorkPos.y, ImGui::GetFrameHeight()) + 10.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowBgAlpha(0.8f);
  if (ImGui::Begin(trWindow("Inventory", "inventory").c_str(), &showInventory, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::SeparatorText(tr("Carrying"));
    if (inventory.all().empty()) {
      ImGui::TextDisabled("%s", tr("nothing"));
    }
    for (auto const &[kind, count] : inventory.all()) {
      ImGui::Text("%u  %s", count, itemName(kind).c_str());
    }
    ImGui::TextDisabled("%s", tr("Right click a chest or machine to take items out of it or put some in."));
    // Something to put in a machine to try it, without having to mine it first.
    if (ImGui::CollapsingHeader(tr("Give myself (for trying things)"))) {
      for (std::size_t kind = 0; kind < props.getKinds().size(); ++kind) {
        if (props.getKinds()[kind].machine.role != Role::Item) {
          continue;
        }
        ImGui::PushID(static_cast<int>(kind));
        if (ImGui::Button(("+" + std::to_string(GIVE_COUNT) + "  " + itemName(static_cast<uint32_t>(kind))).c_str())) {
          inventory.add(static_cast<uint32_t>(kind), GIVE_COUNT);
        }
        ImGui::PopID();
      }
    }
  }
  ImGui::End();
}

void InventoryWindow::drawMachine() {
  if (!machine) {
    return;
  }
  // A machine that was taken away closes its window.
  if (!factory.holdsItems(*machine)) {
    machine.reset();
    return;
  }
  ImGuiViewport const *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + 10.0f, std::max(viewport->WorkPos.y, ImGui::GetFrameHeight()) + 200.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowBgAlpha(0.8f);
  bool open = true;
  // (The title has an id of its own, so that it can follow the machine's name.)
  if (ImGui::Begin((factory.getName(*machine) + "###machine").c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextUnformatted(factory.describe(*machine).c_str());

    ImGui::SeparatorText(tr("Inside"));
    std::map<uint32_t, uint32_t> const held = factory.getHeld(*machine);
    if (held.empty()) {
      ImGui::TextDisabled("%s", tr("nothing"));
    }
    for (auto const &[kind, count] : held) {
      ImGui::PushID(static_cast<int>(kind));
      ImGui::Text("%u  %s", count, itemName(kind).c_str());
      // (Only as many as the inventory can hold.)
      uint32_t const fits = Inventory::MAX_COUNT - std::min(inventory.count(kind), Inventory::MAX_COUNT);
      ImGui::SameLine();
      if (ImGui::SmallButton(tr("Take 1"))) {
        inventory.add(kind, factory.take(*machine, kind, std::min(1u, fits)));
      }
      ImGui::SameLine();
      if (ImGui::SmallButton(tr("Take all"))) {
        inventory.add(kind, factory.take(*machine, kind, std::min(count, fits)));
      }
      ImGui::PopID();
    }

    ImGui::SeparatorText(tr("Put in"));
    bool any = false;
    std::map<uint32_t, uint32_t> const carried = inventory.all();
    for (auto const &[kind, count] : carried) {
      uint32_t const room = factory.getRoom(*machine, kind);
      if (room == 0) {
        continue;
      }
      any = true;
      ImGui::PushID(static_cast<int>(kind));
      ImGui::Text("%u  %s", count, itemName(kind).c_str());
      ImGui::SameLine();
      if (ImGui::SmallButton(tr("Put 1"))) {
        inventory.remove(kind, factory.put(*machine, kind, 1));
      }
      ImGui::SameLine();
      if (ImGui::SmallButton(tr("Put all"))) {
        inventory.remove(kind, factory.put(*machine, kind, std::min(count, room)));
      }
      ImGui::PopID();
    }
    if (!any) {
      ImGui::TextDisabled("%s", tr("nothing you carry fits"));
    }
  }
  ImGui::End();
  if (!open) {
    machine.reset();
  }
}
