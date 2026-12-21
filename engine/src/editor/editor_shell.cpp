#include <meridian/editor/editor_shell.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace meridian::editor {

namespace {

constexpr const char *kSettingsTitle = "Settings###settings";

} // namespace

void EditorShell::attach(app::App &app) {
  console_.emplace(app.commands);
  debug_.setRun([this](const std::string &line) { run(line); });
  editor_.setQuit([&app] { app.window.close(); });
  editor_.setControls({
      "F1: editor on/off (off: the game, mouse-look always on)",
      "Right mouse held over the view: look around; WASD, Space/Ctrl up/down, Shift faster",
      "Mouse wheel while flying: fly speed",
      "Left click in the view: select what a pixel shows (Details)",
      "F2 settings, G look/grade, F3 performance, F5 next debug view, F6 report",
      "F7 freeze time, F8 solo/hide the centre pick, F9 path tracing, Esc quit",
      "Console: help lists commands; Up/Down walk the history",
  });
  editor_.setFileMenu([this, &app] { fileMenu(app); });
  editor_.addMenu("View", [this, &app] { viewMenu(app); });
  editor_.addMenu("World", [this, &app] {
    ImGui::MenuItem("Freeze time", "F7", &app.clock.frozen);
    ImGui::MenuItem("Walk (on the ground)", "F", &app.walking);
    if (worldMenu_) {
      worldMenu_();
    }
  });
  editor_.setToolbar([this, &app] { toolbar(app); });
  editor_.setStatusBar([this, &app] { statusBar(app); });

  addPanel({.title = kSettingsTitle, .dock = Dock::Left, .draw = [this, &app] {
              settingsPanel(app);
            }});
  addPanel({.title = "Details", .dock = Dock::Right, .draw = [this, &app] {
              debug_.draw(app.renderer);
            }});
  addPanel({.title = "Camera", .dock = Dock::Right, .draw = [this, &app] { cameraPanel(app); }});
  if (extend_) {
    extend_(*this, app);
  }
  addPanel({.title = "Console", .dock = Dock::Bottom, .draw = [this] { console_->draw(); }});
  addPanel({.title = "Stats", .dock = Dock::Bottom, .draw = [this, &app] {
              stats_.draw(app.renderer);
            }});
}

void EditorShell::setActive(app::App &app, bool active) {
  active_ = active;
  flying_ = false;
  if (!active) {
    return;
  }
  applyEditorStyle();
  app.window.setCursorCaptured(false);
  if (!opened_) {
    opened_ = true;
    console_->log("Meridian editor. help lists the commands; F1 switches to the game.");
    for (const std::string &line : app.options.editorCommands) {
      run(line);
    }
  }
}

void EditorShell::toggleSettings() { editor_.togglePanel(kSettingsTitle); }

// The editor keeps the cursor free; the right mouse button held over the
// view flies the camera, as engine viewports do.
void EditorShell::updateInput(app::App &app) {
  const bool rightDown = app.window.isMouseButtonDown(MouseButton::Right);
  if (rightDown && !flying_ && editor_.viewportHovered()) {
    flying_ = true;
    dropTextFocus_ = true;
    app.window.setCursorCaptured(true);
  } else if (!rightDown && flying_) {
    flying_ = false;
    app.window.setCursorCaptured(false);
  }
  if (flying_) {
    flySpeed_ =
        std::clamp(flySpeed_ * std::pow(1.2f, ImGui::GetIO().MouseWheel), 0.05f, 20.0f);
  }
}

void EditorShell::draw(app::App &app) {
  if (dropTextFocus_) {
    ImGui::SetWindowFocus(nullptr);
    dropTextFocus_ = false;
  }
  editor_.draw();
  loadPresetPopup();
  // A left click in the view selects what that pixel shows.
  if (!flying_ && editor_.viewportHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    const ImGuiIO &io = ImGui::GetIO();
    const float fx = std::clamp(io.MousePos.x / std::max(io.DisplaySize.x, 1.0f), 0.0f, 1.0f);
    const float fy = std::clamp(io.MousePos.y / std::max(io.DisplaySize.y, 1.0f), 0.0f, 1.0f);
    const uint32_t width = app.renderer.renderWidth(), height = app.renderer.renderHeight();
    app.select(std::min(uint32_t(fx * float(width)), width - 1),
               std::min(uint32_t(fy * float(height)), height - 1));
  }
}

void EditorShell::selected(const std::optional<PixelPick> &pick, uint32_t x, uint32_t y) {
  debug_.select(pick);
  if (pick) {
    console_->log(std::string("selected ") + pickKindName(pick->kind) + " at " +
                  std::to_string(x) + "," + std::to_string(y) +
                  (pick->meshName.empty() ? "" : " mesh " + pick->meshName) +
                  (pick->materialName.empty() ? "" : " material " + pick->materialName));
  }
}

void EditorShell::log(const std::string &line) { console_->log(line); }

void EditorShell::fileMenu(app::App &app) {
  if (ImGui::MenuItem("Save settings preset")) {
    run("save-preset");
  }
  if (ImGui::MenuItem("Load settings preset...")) {
    openLoadPreset_ = true;
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Screenshot")) {
    run("capture");
  }
  if (ImGui::MenuItem("Report bundle", "F6")) {
    app.requestReport();
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Restart with these settings", nullptr, false,
                      !app.settings.staged().empty() ||
                          !app.settings.entries(control::Layer::Live).empty())) {
    run("restart");
  }
}

void EditorShell::viewMenu(app::App &app) {
  for (uint32_t v = 0; v < uint32_t(DebugView::Count); ++v) {
    const DebugView view = DebugView(v);
    if (ImGui::MenuItem(debugViewName(view), nullptr, app.renderer.debugView() == view)) {
      run(std::string("debug-view ") + debugViewName(view));
    }
  }
  ImGui::Separator();
  if (ImGui::MenuItem("Clear solo/hide", nullptr, false,
                      app.renderer.debugFilter().mode != DebugFilterMode::None)) {
    run("filter clear");
  }
}

void EditorShell::toolbar(app::App &app) {
  if (ImGui::Button(app.walking ? "Walk" : "Fly")) {
    app.walking = !app.walking;
  }
  ImGui::SetItemTooltip("Fly or walk on the ground (F)");
  ImGui::SameLine();
  if (ImGui::Button(app.clock.frozen ? "Time: frozen" : "Time: running")) {
    app.clock.frozen = !app.clock.frozen;
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(170.0f);
  if (ImGui::BeginCombo("##view", debugViewName(app.renderer.debugView()))) {
    for (uint32_t v = 0; v < uint32_t(DebugView::Count); ++v) {
      const DebugView view = DebugView(v);
      if (ImGui::Selectable(debugViewName(view), app.renderer.debugView() == view)) {
        run(std::string("debug-view ") + debugViewName(view));
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("Debug view (F5 cycles)");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(150.0f);
  ImGui::SliderFloat("##speed", &flySpeed_, 0.05f, 20.0f, "speed x%.2f",
                     ImGuiSliderFlags_Logarithmic);
  ImGui::SetItemTooltip("Fly speed (mouse wheel while flying)");
  ImGui::SameLine();
  if (ImGui::Button("Screenshot")) {
    run("capture");
  }
  ImGui::SameLine();
  if (ImGui::Button("Save preset")) {
    run("save-preset");
  }
  if (!app.settings.staged().empty()) {
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.12f, 0.08f, 1.0f));
    if (ImGui::Button("Restart to apply")) {
      run("restart");
    }
    ImGui::PopStyleColor();
  }
  ImGui::SameLine(ImGui::GetWindowWidth() - 230.0f);
  ImGui::TextDisabled("GPU %.2f ms   %.0f fps", app.renderer.gpuFrameMs(),
                      ImGui::GetIO().Framerate);
}

void EditorShell::statusBar(app::App &app) {
  const Camera &camera = app.camera;
  ImGui::Text("%.1f, %.1f, %.1f   yaw %.2f pitch %.2f", camera.position.x, camera.position.y,
              camera.position.z, camera.yaw, camera.pitch);
  ImGui::SameLine(0.0f, 30.0f);
  if (const auto &pick = debug_.selection()) {
    ImGui::Text("selected: %s %s", pickKindName(pick->kind),
                pick->meshName.empty() ? pick->materialName.c_str() : pick->meshName.c_str());
    ImGui::SameLine(0.0f, 30.0f);
  }
  ImGui::TextDisabled("%zu live edit(s)%s   right mouse: fly   left click: select   F1: game",
                      app.settings.entries(control::Layer::Live).size(),
                      app.settings.staged().empty() ? "" : ", restart pending");
}

void EditorShell::settingsPanel(app::App &app) {
  const control::InspectorResult edit = inspector_.drawContents(app.settings);
  if (edit.changed) {
    app.settingsChanged();
  }
  for (const std::string &command : edit.commands) {
    console_->log(command);
  }
  if (edit.restart) {
    run("restart");
  }
}

void EditorShell::cameraPanel(app::App &app) {
  Camera &camera = app.camera;
  float position[3] = {camera.position.x, camera.position.y, camera.position.z};
  if (ImGui::DragFloat3("position", position, 0.5f, 0.0f, 0.0f, "%.1f")) {
    camera.position = {position[0], position[1], position[2]};
  }
  ImGui::DragFloat("yaw", &camera.yaw, 0.005f, 0.0f, 0.0f, "%.3f rad");
  ImGui::SliderFloat("pitch", &camera.pitch, -1.5f, 1.5f, "%.3f rad");
  ImGui::SliderFloat("fly speed", &flySpeed_, 0.05f, 20.0f, "x%.2f",
                     ImGuiSliderFlags_Logarithmic);
  ImGui::Checkbox("walk on the ground", &app.walking);
  ImGui::Text("Field of view %.0f deg (Grade panel)", app.game.horizontalFovDegrees());
  if (ImGui::Button("Copy as --camera")) {
    const control::Result line = app.commands.run("camera");
    ImGui::SetClipboardText(line.message.c_str());
    console_->log(line.message + "  (copied)");
  }
  ImGui::SameLine();
  if (ImGui::Button("Back to start")) {
    camera = app.startCamera;
  }
}

void EditorShell::loadPresetPopup() {
  if (openLoadPreset_) {
    ImGui::OpenPopup("Load settings preset");
    openLoadPreset_ = false;
  }
  if (!ImGui::BeginPopupModal("Load settings preset", nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  ImGui::TextUnformatted("A preset file ({\"settings\": {...}}), as --settings takes:");
  ImGui::SetNextItemWidth(480.0f);
  const bool enter = ImGui::InputText("##path", presetPath_, sizeof(presetPath_),
                                      ImGuiInputTextFlags_EnterReturnsTrue);
  if (enter || ImGui::Button("Load")) {
    run(std::string("load-preset ") + presetPath_);
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel")) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

} // namespace meridian::editor
