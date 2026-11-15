#include "Debug/DebugWindows.hpp"

#include <algorithm>
#include <cfloat>
#include <cstring>
#include <format>
#include <numeric>

#include <imgui.h>

#include "Input/Binding.hpp"
#include "Memory/Category.hpp"

namespace debugui {

namespace {

logging::Channel const channel{"render.ui"};

ImVec4 colorOf(logging::Level level) {
  switch (level) {
  case logging::Level::Trace:
    return ImVec4(0.55f, 0.55f, 0.55f, 1.0f);
  case logging::Level::Debug:
    return ImVec4(0.65f, 0.75f, 0.85f, 1.0f);
  case logging::Level::Info:
    return ImVec4(0.90f, 0.90f, 0.90f, 1.0f);
  case logging::Level::Warning:
    return ImVec4(1.0f, 0.80f, 0.30f, 1.0f);
  case logging::Level::Error:
    return ImVec4(1.0f, 0.45f, 0.40f, 1.0f);
  default:
    return ImVec4(1.0f, 0.25f, 0.55f, 1.0f);
  }
}

int historyCallback(ImGuiInputTextCallbackData *data) {
  auto &self = *static_cast<std::pair<std::vector<std::string> const *, int *> *>(data->UserData);
  std::vector<std::string> const &commands = *self.first;
  int &position = *self.second;
  if (data->EventFlag != ImGuiInputTextFlags_CallbackHistory || commands.empty()) {
    return 0;
  }
  int const before = position;
  if (data->EventKey == ImGuiKey_UpArrow) {
    position = position < 0 ? static_cast<int>(commands.size()) - 1 : std::max(position - 1, 0);
  } else if (data->EventKey == ImGuiKey_DownArrow && position >= 0) {
    ++position;
    if (position >= static_cast<int>(commands.size())) {
      position = -1;
    }
  }
  if (before != position) {
    std::string const &text = position >= 0 ? commands[static_cast<std::size_t>(position)] : std::string();
    data->DeleteChars(0, data->BufTextLen);
    data->InsertChars(0, text.c_str());
  }
  return 0;
}

bool containsIgnoringCase(std::string_view text, std::string_view part) {
  if (part.empty()) {
    return true;
  }
  auto const lower = [](char c) { return static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c); };
  return std::search(text.begin(), text.end(), part.begin(), part.end(), [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
}

} // namespace

// ---- FrameHistory ----

FrameHistory::FrameHistory(std::size_t capacity) : values_(std::max<std::size_t>(capacity, 1), 0.0f) {}

void FrameHistory::push(float value) {
  values_[next_] = value;
  next_ = (next_ + 1) % values_.size();
  count_ = std::min(count_ + 1, values_.size());
}

std::vector<float> FrameHistory::ordered() const {
  std::vector<float> result;
  result.reserve(count_);
  std::size_t const first = (next_ + values_.size() - count_) % values_.size();
  for (std::size_t i = 0; i < count_; ++i) {
    result.push_back(values_[(first + i) % values_.size()]);
  }
  return result;
}

float FrameHistory::maximum() const noexcept {
  float result = 0.0f;
  for (std::size_t i = 0; i < count_; ++i) {
    result = std::max(result, values_[(next_ + values_.size() - 1 - i) % values_.size()]);
  }
  return result;
}

float FrameHistory::average() const noexcept {
  if (count_ == 0) {
    return 0.0f;
  }
  double sum = 0.0;
  for (std::size_t i = 0; i < count_; ++i) {
    sum += values_[(next_ + values_.size() - 1 - i) % values_.size()];
  }
  return static_cast<float>(sum / static_cast<double>(count_));
}

void FrameHistory::clear() noexcept {
  next_ = 0;
  count_ = 0;
}

// ---- Text ----

std::vector<std::string> frameWindowLines(FrameWindowData const &data) {
  std::vector<std::string> lines;
  lines.push_back(std::format("{:.1f} frames per second", data.framesPerSecond));
  lines.push_back(std::format("CPU {:.3f} ms", data.cpuMilliseconds));
  lines.push_back(data.gpuMilliseconds < 0.0 ? std::string("GPU not measured") : std::format("GPU {:.3f} ms", data.gpuMilliseconds));
  lines.push_back(std::format("present mode {}, {} frames in flight", data.presentMode, data.framesInFlight));
  lines.push_back(std::format("{} drawn, {} skipped", data.framesDrawn, data.framesSkipped));
  lines.push_back(std::format("graph: {} passes ({} culled), {} barriers in {} calls", data.execute.passes, data.execute.culled, data.execute.barriers,
                              data.execute.barrierCalls));
  lines.push_back(std::format("transient images: {} holding {} (made {}, reused {}, dropped {})", data.pool.images, memory::formatBytes(data.pool.bytes),
                              data.pool.made, data.pool.reused, data.pool.dropped));
  lines.push_back(std::format("UI: {} commands, {} vertices, {} indices", data.ui.commands, data.ui.vertices, data.ui.indices));
  lines.push_back(std::format("validation messages: {}", data.validationMessages));
  return lines;
}

std::string describeBarrier(rhi::graph::Barrier const &barrier) {
  return std::format("{} / {} -> {} / {}, {} -> {}", vk::to_string(barrier.srcStage), vk::to_string(barrier.srcAccess), vk::to_string(barrier.dstStage),
                     vk::to_string(barrier.dstAccess), vk::to_string(barrier.oldLayout), vk::to_string(barrier.newLayout));
}

// ---- The windows ----

DebugWindows::DebugWindows(app::Application &application) : application_(application) {
  input::ActionDesc desc;
  desc.defaults = {input::keyBinding(input::Key::F1)};
  desc.label = "debug.windows";
  auto id = application.actions().registerAction(toggleAction, std::move(desc));
  if (id) {
    toggle_ = *id;
  } else {
    logging::error(channel, "cannot register the action {}: {}", toggleAction, id.error());
  }
}

void DebugWindows::draw(input::InputState const &input, FrameWindowData const &frame, rhi::graph::Plan const *plan, PassTimes const &gpuTimes) {
  if (application_.actions().pressed(input, toggle_)) {
    visible_ = !visible_;
  }
  if (!visible_) {
    return;
  }
  if (ImGui::BeginMainMenuBar()) {
    ImGui::MenuItem("Frame", nullptr, &showFrame_);
    ImGui::MenuItem("Render graph", nullptr, &showGraph_);
    ImGui::MenuItem("Console", nullptr, &showConsole_);
    ImGui::EndMainMenuBar();
  }
  if (showFrame_) {
    drawFrameWindow(frame);
  }
  if (showGraph_) {
    drawGraphWindow(plan, gpuTimes);
  }
  if (showConsole_) {
    drawConsoleWindow();
  }
}

void DebugWindows::drawFrameWindow(FrameWindowData const &frame) {
  ImGui::SetNextWindowSize(ImVec2(420, 360), ImGuiCond_FirstUseEver);
  if (ImGui::Begin("Frame", &showFrame_)) {
    for (std::string const &line : frameWindowLines(frame)) {
      ImGui::TextUnformatted(line.c_str());
    }
    if (frame.cpuHistory != nullptr && frame.cpuHistory->size() > 0) {
      std::vector<float> const values = frame.cpuHistory->ordered();
      std::string const caption = std::format("CPU, mean {:.2f} ms, longest {:.2f} ms", frame.cpuHistory->average(), frame.cpuHistory->maximum());
      ImGui::PlotLines("##cpu", values.data(), static_cast<int>(values.size()), 0, caption.c_str(), 0.0f, FLT_MAX, ImVec2(-1.0f, 60.0f));
    }
    if (frame.gpuHistory != nullptr && frame.gpuHistory->size() > 0) {
      std::vector<float> const values = frame.gpuHistory->ordered();
      std::string const caption = std::format("GPU, mean {:.2f} ms, longest {:.2f} ms", frame.gpuHistory->average(), frame.gpuHistory->maximum());
      ImGui::PlotLines("##gpu", values.data(), static_cast<int>(values.size()), 0, caption.c_str(), 0.0f, FLT_MAX, ImVec2(-1.0f, 60.0f));
    }
  }
  ImGui::End();
}

void DebugWindows::drawGraphWindow(rhi::graph::Plan const *plan, PassTimes const &gpuTimes) {
  ImGui::SetNextWindowSize(ImVec2(760, 420), ImGuiCond_FirstUseEver);
  if (ImGui::Begin("Render graph", &showGraph_)) {
    if (plan == nullptr) {
      ImGui::TextUnformatted("no graph has been compiled yet");
    } else {
      ImGui::Text("%zu passes (%u culled), %u barriers, transient %s, peak %s, aliasable %s", plan->passes.size(), plan->culledPasses, plan->barrierCount,
                  memory::formatBytes(plan->transientBytes).c_str(), memory::formatBytes(plan->peakBytes).c_str(),
                  memory::formatBytes(plan->aliasableBytes).c_str());
      if (ImGui::BeginTable("passes", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("pass", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("barriers");
        ImGui::TableSetupColumn("GPU ms");
        ImGui::TableHeadersRow();
        for (std::size_t index = 0; index < plan->passes.size(); ++index) {
          rhi::graph::PlannedPass const &pass = plan->passes[index];
          ImGui::TableNextRow();
          ImGui::TableNextColumn();
          ImGui::Text("%zu", index);
          ImGui::TableNextColumn();
          std::string const label = std::format("{}{}###pass{}", pass.name, pass.culled ? " (culled)" : "", index);
          bool const open = ImGui::TreeNodeEx(label.c_str(), pass.barriers.empty() ? ImGuiTreeNodeFlags_Leaf : ImGuiTreeNodeFlags_None);
          ImGui::TableNextColumn();
          ImGui::Text("%zu", pass.barriers.size());
          ImGui::TableNextColumn();
          std::optional<double> const ms = gpuTimes ? gpuTimes(pass.name) : std::nullopt;
          if (ms) {
            ImGui::Text("%.3f", *ms);
          } else {
            ImGui::TextUnformatted("-");
          }
          if (open) {
            for (rhi::graph::PlannedBarrier const &barrier : pass.barriers) {
              std::string const &resource = plan->resources[barrier.resource].name;
              ImGui::TextWrapped("%s: %s", resource.c_str(), describeBarrier(barrier.barrier).c_str());
            }
            ImGui::TreePop();
          }
        }
        ImGui::EndTable();
      }
      if (ImGui::CollapsingHeader("Resources")) {
        if (ImGui::BeginTable("resources", 6, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
          ImGui::TableSetupColumn("resource", ImGuiTableColumnFlags_WidthStretch);
          ImGui::TableSetupColumn("origin");
          ImGui::TableSetupColumn("format");
          ImGui::TableSetupColumn("size");
          ImGui::TableSetupColumn("bytes");
          ImGui::TableSetupColumn("passes");
          ImGui::TableHeadersRow();
          for (rhi::graph::PlannedResource const &resource : plan->resources) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(resource.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(resource.origin == rhi::graph::Origin::Transient ? "transient" : "imported");
            ImGui::TableNextColumn();
            if (resource.kind == rhi::graph::ResourceKind::Image) {
              ImGui::TextUnformatted(vk::to_string(resource.desc.format).c_str());
              ImGui::TableNextColumn();
              ImGui::Text("%ux%u", resource.desc.extent.width, resource.desc.extent.height);
            } else {
              ImGui::TextUnformatted("memory");
              ImGui::TableNextColumn();
              ImGui::TextUnformatted("-");
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(memory::formatBytes(resource.bytes).c_str());
            ImGui::TableNextColumn();
            if (resource.live()) {
              ImGui::Text("%d to %d", resource.firstPass, resource.lastPass);
            } else {
              ImGui::TextUnformatted("unused");
            }
          }
          ImGui::EndTable();
        }
      }
    }
  }
  ImGui::End();
}

void DebugWindows::runConsoleLine() {
  std::string const text(line_.data());
  line_[0] = '\0';
  if (text.empty()) {
    return;
  }
  output_.emplace_back(true, "> " + text);
  if (commandHistory_.empty() || commandHistory_.back() != text) {
    commandHistory_.push_back(text);
  }
  historyPosition_ = -1;
  cvar::CommandResult const result = application_.console().execute(text);
  if (!result.text.empty()) {
    output_.emplace_back(false, result.ok ? result.text : "error: " + result.text);
  }
  while (output_.size() > 500) {
    output_.erase(output_.begin());
  }
  autoScroll_ = true;
}

void DebugWindows::drawConsoleWindow() {
  ImGui::SetNextWindowSize(ImVec2(760, 320), ImGuiCond_FirstUseEver);
  if (ImGui::Begin("Console", &showConsole_)) {
    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputTextWithHint("##filter", "filter by channel", filter_.data(), filter_.size());
    ImGui::SameLine();
    ImGui::Checkbox("follow", &autoScroll_);
    float const footer = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginChild("lines", ImVec2(0, -footer), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
      std::string_view const filter(filter_.data());
      for (logging::MemorySink::Entry const &entry : logging::recent().entries()) {
        if (!containsIgnoringCase(entry.channel, filter)) {
          continue;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(entry.level));
        ImGui::TextUnformatted(std::format("{:9.3f} {:<7} {:<14} {}", entry.seconds, logging::levelName(entry.level), entry.channel, entry.message).c_str());
        ImGui::PopStyleColor();
      }
      for (auto const &[isCommand, text] : output_) {
        ImGui::PushStyleColor(ImGuiCol_Text, isCommand ? ImVec4(0.6f, 0.9f, 0.6f, 1.0f) : ImVec4(0.9f, 0.9f, 0.9f, 1.0f));
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopStyleColor();
      }
      if (autoScroll_) {
        ImGui::SetScrollHereY(1.0f);
      }
    }
    ImGui::EndChild();
    std::pair<std::vector<std::string> const *, int *> user{&commandHistory_, &historyPosition_};
    ImGuiInputTextFlags const flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory;
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputText("##command", line_.data(), line_.size(), flags, historyCallback, &user)) {
      runConsoleLine();
      focusInput_ = true;
    }
    if (focusInput_) {
      ImGui::SetKeyboardFocusHere(-1);
      focusInput_ = false;
    }
  }
  ImGui::End();
}

} // namespace debugui
