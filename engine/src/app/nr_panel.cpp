#include "nr_panel.h"

#include <imgui.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include <unistd.h>

namespace meridian::app {

void NrPanel::handleToggle(const Window &window) {
  const bool nDown = window.isKeyDown(Key::N);
  if (nDown && !nWasDown_ && !ImGui::GetIO().WantTextInput) {
    setVisible(!visible_);
  }
  nWasDown_ = nDown;
}

void NrPanel::setVisible(bool visible) {
  visible_ = visible;
  if (visible_) {
    refresh();
  }
}

void NrPanel::refresh() {
  values_.clear();
  shm_ = "/tmp/dlssnr-" + std::to_string(getuid()) + "/shm.bin";
  if (!std::filesystem::exists(shm_)) {
    return;
  }
  const std::string command = "dlssnr-shmctl '" + shm_ + "' settings 2>/dev/null";
  FILE *pipe = popen(command.c_str(), "r");
  if (!pipe) {
    return;
  }
  char key[64];
  float value;
  while (std::fscanf(pipe, " %63[^=]=%f", key, &value) == 2) {
    values_[key] = value;
  }
  pclose(pipe);
}

void NrPanel::set(const char *key, float value) {
  values_[key] = value;
  char command[512];
  std::snprintf(command, sizeof(command), "dlssnr-shmctl '%s' set %s %g >/dev/null 2>&1",
                shm_.c_str(), key, value);
  if (std::system(command) != 0) {
    values_.clear();
  }
}

void NrPanel::draw() {
  ImGui::SetNextWindowPos({480, 16}, ImGuiCond_FirstUseEver);
  ImGui::Begin("Neural Rendering", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
  if (values_.empty()) {
    ImGui::TextUnformatted("No helper: run dlssnr-helper start, launch with VKLayer_DLSS5=1.");
    if (ImGui::Button("Retry")) {
      refresh();
    }
    ImGui::End();
    return;
  }
  auto has = [&](const char *key) { return values_.find(key) != values_.end(); };
  auto checkbox = [&](const char *label, const char *key) {
    if (!has(key)) {
      return;
    }
    bool on = values_[key] != 0.0f;
    if (ImGui::Checkbox(label, &on)) {
      set(key, on ? 1.0f : 0.0f);
    }
  };
  // Applied on release: every change starts the helper's tool once.
  auto slider = [&](const char *label, const char *key, float min, float max) {
    if (!has(key)) {
      return;
    }
    ImGui::SliderFloat(label, &values_[key], min, max, "%.2f");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      set(key, values_[key]);
    }
  };
  auto integer = [&](const char *label, const char *key, int min, int max) {
    if (!has(key)) {
      return;
    }
    int value = static_cast<int>(values_[key]);
    ImGui::SliderInt(label, &value, min, max);
    values_[key] = static_cast<float>(value);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      set(key, values_[key]);
    }
  };
  auto combo = [&](const char *label, const char *key, const char *items) {
    if (!has(key)) {
      return;
    }
    int value = static_cast<int>(values_[key]);
    if (ImGui::Combo(label, &value, items)) {
      set(key, static_cast<float>(value));
    }
  };

  checkbox("enabled", "enabled");
  ImGui::SameLine();
  checkbox("apply model", "applymodel");
  integer("passes", "passes", 1, 8);
  slider("working scale", "workingscale", 0.25f, 1.0f);
  combo("style", "style", "default\0natural\0cinematic\0");

  ImGui::SeparatorText("Model");
  slider("intensity", "intensity", 0.0f, 2.0f);
  slider("local tone", "localtone", 0.0f, 2.0f);
  slider("local structure", "localstructure", 0.0f, 2.0f);
  slider("sharpness", "sharpness", 0.0f, 1.0f);

  ImGui::SeparatorText("Edit");
  checkbox("raw model output (bypass)", "bypass");
  combo("transfer", "transfer", "classic\0matched residual\0native + edit\0");
  slider("detail", "detail", 0.0f, 4.0f);
  slider("colour", "colour", 0.0f, 4.0f);
  slider("highlight guard", "guard", 0.0f, 4.0f);
  slider("colour trust", "colourtrust", 0.0f, 400.0f);

  ImGui::SeparatorText("Compare");
  checkbox("split view", "compare");
  slider("split", "comparesplit", 0.0f, 1.0f);
  combo("debug view", "debugview", "off\0proxy\0model\0amplified edit\0");
  checkbox("estimated motion vectors", "mvec");

  ImGui::Separator();
  if (ImGui::Button("Reload")) {
    refresh();
  }
  ImGui::End();
}

} // namespace meridian::app
