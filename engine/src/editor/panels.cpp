#include <meridian/editor/panels.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <tuple>

namespace meridian::editor {

// ---- Console -------------------------------------------------------------------

void Console::add(std::string_view text, int kind) {
  size_t begin = 0;
  while (begin <= text.size()) {
    const size_t end = std::min(text.find('\n', begin), text.size());
    lines_.push_back({std::string(text.substr(begin, end - begin)), kind});
    begin = end + 1;
  }
  constexpr size_t kMaxLines = 2000;
  if (lines_.size() > kMaxLines) {
    lines_.erase(lines_.begin(), lines_.begin() + static_cast<long>(lines_.size() - kMaxLines));
  }
  scrollToBottom_ = true;
}

void Console::log(std::string_view text, bool error) {
  add(text, error ? 2 : 1);
  std::printf("%.*s\n", static_cast<int>(text.size()), text.data());
  std::fflush(stdout);
}

control::Result Console::run(std::string_view line) {
  add(std::string("> ") + std::string(line), 0);
  std::printf("%.*s\n", static_cast<int>(line.size()), line.data());
  const control::Result result = commands_.run(line);
  if (!result.message.empty()) {
    add(result.message, result.ok ? 1 : 2);
    std::printf("%s%s\n", result.ok ? "" : "error: ", result.message.c_str());
  }
  std::fflush(stdout);
  return result;
}

void Console::draw() {
  const float inputHeight = ImGui::GetFrameHeightWithSpacing();
  if (ImGui::BeginChild("##log", ImVec2(0, -inputHeight), ImGuiChildFlags_None,
                        ImGuiWindowFlags_HorizontalScrollbar)) {
    for (const Line &line : lines_) {
      const ImVec4 colour = line.kind == 0   ? ImVec4(0.55f, 0.75f, 1.0f, 1.0f)
                            : line.kind == 2 ? ImVec4(1.0f, 0.45f, 0.4f, 1.0f)
                                             : ImVec4(0.85f, 0.86f, 0.88f, 1.0f);
      ImGui::TextColored(colour, "%s", line.text.c_str());
    }
    if (scrollToBottom_) {
      ImGui::SetScrollHereY(1.0f);
      scrollToBottom_ = false;
    }
  }
  ImGui::EndChild();

  struct History {
    static int callback(ImGuiInputTextCallbackData *data) {
      auto *self = static_cast<Console *>(data->UserData);
      if (data->EventFlag != ImGuiInputTextFlags_CallbackHistory || self->history_.empty()) {
        return 0;
      }
      const int size = static_cast<int>(self->history_.size());
      if (data->EventKey == ImGuiKey_UpArrow) {
        self->historyPos_ = self->historyPos_ < 0 ? size - 1 : std::max(0, self->historyPos_ - 1);
      } else if (data->EventKey == ImGuiKey_DownArrow) {
        self->historyPos_ = self->historyPos_ < 0 || self->historyPos_ + 1 >= size
                                ? -1
                                : self->historyPos_ + 1;
      }
      data->DeleteChars(0, data->BufTextLen);
      if (self->historyPos_ >= 0) {
        data->InsertChars(0, self->history_[static_cast<size_t>(self->historyPos_)].c_str());
      }
      return 0;
    }
  };
  ImGui::SetNextItemWidth(-1.0f);
  if (focusInput_) {
    ImGui::SetKeyboardFocusHere();
    focusInput_ = false;
  }
  if (ImGui::InputTextWithHint("##command", "command (help lists them)", input_, sizeof(input_),
                               ImGuiInputTextFlags_EnterReturnsTrue |
                                   ImGuiInputTextFlags_CallbackHistory,
                               &History::callback, this)) {
    const std::string line(input_);
    input_[0] = '\0';
    if (!line.empty()) {
      history_.push_back(line);
      historyPos_ = -1;
      run(line);
    }
    focusInput_ = true;
  }
}

// ---- Stats ----------------------------------------------------------------------

void StatsPanel::addFrame(float frameMs) {
  frames_[next_] = frameMs;
  next_ = (next_ + 1) % frames_.size();
  count_ = std::min(count_ + 1, frames_.size());
}

void StatsPanel::draw(const Renderer &renderer) {
  float values[std::tuple_size_v<decltype(frames_)>];
  float sum = 0.0f, worst = 0.0f;
  for (size_t i = 0; i < count_; ++i) {
    const float v = frames_[(next_ + frames_.size() - count_ + i) % frames_.size()];
    values[i] = v;
    sum += v;
    worst = std::max(worst, v);
  }
  const float mean = count_ ? sum / static_cast<float>(count_) : 0.0f;
  ImGui::Text("%.1f fps   frame %.2f ms   GPU %.2f ms   CPU wait %.2f ms",
              mean > 0.0f ? 1000.0f / mean : 0.0f, mean, renderer.gpuFrameMs(),
              renderer.cpuWaitMs());
  char overlay[48];
  std::snprintf(overlay, sizeof(overlay), "worst %.1f ms", worst);
  ImGui::PlotLines("##frames", values, static_cast<int>(count_), 0, overlay, 0.0f,
                   std::max(16.7f, worst * 1.1f), ImVec2(-1.0f, 54.0f));

  ImGui::Text("Render %ux%u   instances %u   clusters %u   triangles %u   terrain nodes %u",
              renderer.renderWidth(), renderer.renderHeight(), renderer.drawnInstanceCount(),
              renderer.drawnClusterCount(), renderer.drawnTriangleCount(),
              renderer.drawnTerrainNodeCount());
  ImGui::Text("Voxel trees %u   bricks %u   far cells %u", renderer.drawnVoxelTreeCount(),
              renderer.drawnVoxelBrickCount(), renderer.drawnFarCellCount());
  if (const uint32_t dropped = renderer.droppedCullEntryCount()) {
    ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f},
                       "%u entries dropped by full cull lists: the image is incomplete", dropped);
  }
  if (const uint32_t errors = renderer.validationErrorCount()) {
    ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "%u Vulkan validation errors", errors);
  }

  // Passes, slowest first, as bars against the slowest.
  std::vector<PassTime> passes(renderer.gpuPassTimes().begin(), renderer.gpuPassTimes().end());
  std::sort(passes.begin(), passes.end(),
            [](const PassTime &a, const PassTime &b) { return a.ms > b.ms; });
  const float slowest = passes.empty() ? 1.0f : std::max(passes.front().ms, 0.001f);
  if (ImGui::BeginTable("##passes", 3,
                        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                            ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp,
                        ImVec2(0, 0))) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("GPU pass", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed, 60.0f);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableHeadersRow();
    for (const PassTime &pass : passes) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextUnformatted(pass.name);
      ImGui::TableSetColumnIndex(1);
      ImGui::Text("%.3f", pass.ms);
      ImGui::TableSetColumnIndex(2);
      ImGui::ProgressBar(pass.ms / slowest, ImVec2(-1.0f, ImGui::GetTextLineHeight()), "");
    }
    ImGui::EndTable();
  }
}

// ---- Debug views and the selection ------------------------------------------------

namespace {

void rgb(const char *label, const float v[3]) {
  ImGui::Text("%-16s %8.3f %8.3f %8.3f", label, v[0], v[1], v[2]);
}

} // namespace

void DebugPanel::draw(Renderer &renderer) {
  ImGui::SeparatorText("View");
  const DebugView current = renderer.debugView();
  for (uint32_t v = 0; v < static_cast<uint32_t>(DebugView::Count); ++v) {
    const DebugView view = static_cast<DebugView>(v);
    if (ImGui::RadioButton(debugViewName(view), current == view)) {
      if (run_) {
        run_(std::string("debug-view ") + debugViewName(view));
      } else {
        renderer.setDebugView(view);
      }
    }
    if (v % 4 != 3 && v + 1 < static_cast<uint32_t>(DebugView::Count)) {
      ImGui::SameLine();
    }
  }

  ImGui::SeparatorText("Selection");
  if (!selection_) {
    ImGui::TextDisabled("Click in the view to select what a pixel shows.");
    return;
  }
  const PixelPick &p = *selection_;
  ImGui::Text("%s at pixel %u, %u", pickKindName(p.kind), p.x, p.y);
  if (std::isfinite(p.distance)) {
    ImGui::Text("Distance %.2f m", p.distance);
  }
  if (p.kind == PickKind::Triangles || p.kind == PickKind::Voxels) {
    ImGui::Text("Instance %u%s", p.instance, p.placed ? " (placed)" : "");
  }
  if (p.mesh) {
    ImGui::Text("Mesh %u  %s", *p.mesh, p.meshName.c_str());
  }
  if (p.material) {
    ImGui::Text("Material %u  %s", *p.material, p.materialName.c_str());
  }
  if (p.cluster) {
    ImGui::Text("Cluster %u%s", *p.cluster,
                p.lodLevel ? (" at LOD level " + std::to_string(*p.lodLevel)).c_str() : "");
  }
  if (p.farCell) {
    ImGui::Text("Far cell %u", *p.farCell);
  }
  if (p.voxelEdge > 0.0f) {
    ImGui::Text("Voxel edge %.3f m", p.voxelEdge);
  }
  if (p.texelsPerMeter > 0.0f) {
    ImGui::Text("Texels/m %.0f  stretch %.2f", p.texelsPerMeter, p.stretch);
  }
  rgb("base colour", p.baseColor);
  if (p.lit) {
    rgb("sun diffuse", p.sunDiffuse);
    rgb("sun specular", p.sunSpecular);
    rgb("ambient diffuse", p.ambientDiffuse);
    rgb("ambient specular", p.ambientSpecular);
  }
  rgb("HDR (cd/m2)", p.hdr);
  ImGui::Text("EV %+.2f (exposure %.3g)", p.ev, p.exposure);

  const DebugFilter filter = renderer.debugFilter();
  const auto apply = [&](DebugFilterMode mode, bool material, uint32_t target) {
    if (run_) {
      run_(mode == DebugFilterMode::None
               ? std::string("filter clear")
               : std::string("filter ") + (mode == DebugFilterMode::Solo ? "solo " : "hide ") +
                     (material ? "material " : "instance ") + std::to_string(target));
    } else {
      renderer.setDebugFilter({mode, material, target});
    }
  };
  const bool instanceKind = p.kind == PickKind::Triangles || p.kind == PickKind::Voxels;
  ImGui::BeginDisabled(!instanceKind);
  if (ImGui::Button("Solo instance")) {
    apply(DebugFilterMode::Solo, false, p.instance);
  }
  ImGui::SameLine();
  if (ImGui::Button("Hide instance")) {
    apply(DebugFilterMode::Hide, false, p.instance);
  }
  ImGui::EndDisabled();
  ImGui::BeginDisabled(!p.material);
  if (ImGui::Button("Solo material")) {
    apply(DebugFilterMode::Solo, true, p.material.value_or(0));
  }
  ImGui::SameLine();
  if (ImGui::Button("Hide material")) {
    apply(DebugFilterMode::Hide, true, p.material.value_or(0));
  }
  ImGui::EndDisabled();
  ImGui::BeginDisabled(filter.mode == DebugFilterMode::None);
  if (ImGui::Button("Clear filter")) {
    apply(DebugFilterMode::None, false, 0);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Deselect")) {
    selection_.reset();
  }
}

} // namespace meridian::editor
