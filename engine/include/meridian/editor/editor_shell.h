#pragma once

// The editor as an app::Shell: the docked interface (editor.h) with the
// engine's menus, toolbar and panels around any game. A game adds its own
// menu items and panels through `extend`.

#include <meridian/app/app.h>
#include <meridian/control/inspector.h>
#include <meridian/editor/editor.h>
#include <meridian/editor/panels.h>

#include <functional>
#include <optional>

namespace meridian::editor {

class EditorShell final : public app::Shell {
public:
  using Extension = std::function<void(EditorShell &, app::App &)>;
  // `extend` runs once, when the world has loaded.
  explicit EditorShell(Extension extend = {}) : extend_(std::move(extend)) {}

  // ---- For the extension ----
  void addPanel(Panel panel) { editor_.addPanel(std::move(panel)); }
  // Items after the World menu's own.
  void setWorldMenu(std::function<void()> items) { worldMenu_ = std::move(items); }
  // Runs a command as if typed into the console.
  control::Result run(std::string_view line) { return console_->run(line); }

  // ---- app::Shell ----
  void attach(app::App &app) override;
  bool active() const override { return active_; }
  void setActive(app::App &app, bool active) override;
  void updateInput(app::App &app) override;
  bool flying() const override { return flying_; }
  float flySpeed() const override { return flySpeed_; }
  void toggleSettings() override;
  void addFrame(float frameMs) override { stats_.addFrame(frameMs); }
  void log(const std::string &line) override;
  void draw(app::App &app) override;
  void selected(const std::optional<PixelPick> &pick, uint32_t x, uint32_t y) override;

private:
  void fileMenu(app::App &app);
  void viewMenu(app::App &app);
  void toolbar(app::App &app);
  void statusBar(app::App &app);
  void settingsPanel(app::App &app);
  void cameraPanel(app::App &app);
  void loadPresetPopup();

  Extension extend_;
  Editor editor_;
  control::Inspector inspector_;
  std::optional<Console> console_;
  StatsPanel stats_;
  DebugPanel debug_;
  std::function<void()> worldMenu_;
  bool active_ = false;
  bool opened_ = false;        // --editor-command has run
  bool flying_ = false;        // right mouse held over the view
  bool dropTextFocus_ = false; // WASD fly, not type into the console
  float flySpeed_ = 1.0f;
  bool openLoadPreset_ = false;
  char presetPath_[512] = "presets/";
};

} // namespace meridian::editor
