#pragma once

// The editor shell: a main menu bar, a toolbar, a status bar and a
// dockspace whose centre stays open on the 3D view (the scene draws behind
// it), with dockable panels around it, as engine editors lay out. Panels are
// registered by whoever owns their data: the engine's (settings, console,
// stats, debug views and the selection) and the game's (camera, look).
//
// Call draw() between Renderer::beginOverlay and Renderer::draw.

#include <imgui.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace meridian::editor {

// Where a panel docks in the default layout.
enum class Dock { Left, Right, Bottom, Floating };

struct Panel {
  std::string title; // the ImGui window title (unique)
  Dock dock = Dock::Floating;
  bool open = true;
  // Draws the panel's contents inside its window (Begin/End are the
  // shell's).
  std::function<void()> draw = {};
  // A panel that draws its own window (Begin/End), e.g. an older panel:
  // the shell only docks and toggles it.
  bool ownsWindow = false;
  // For ownsWindow panels: whether the window is shown, and showing it.
  std::function<bool()> isOpen = {};
  std::function<void(bool)> setOpen = {};
};

class Editor {
public:
  void addPanel(Panel panel);
  // Shows or hides a panel the shell draws (by title); false if none.
  bool togglePanel(std::string_view title);
  // A menu of the main menu bar, after File and before View and Help.
  void addMenu(std::string name, std::function<void()> items);
  // Items of the File menu (before Quit).
  void setFileMenu(std::function<void()> items) { fileMenu_ = std::move(items); }
  void setToolbar(std::function<void()> toolbar) { toolbar_ = std::move(toolbar); }
  void setStatusBar(std::function<void()> status) { status_ = std::move(status); }
  void setQuit(std::function<void()> quit) { quit_ = std::move(quit); }
  // Lines for Help > Controls.
  void setControls(std::vector<std::string> lines) { controls_ = std::move(lines); }

  void draw();

  // The open centre of the dockspace (the 3D view), in ImGui coordinates,
  // and whether the mouse is over it and no panel takes the mouse; from the
  // last draw().
  ImVec2 viewportMin() const { return viewportMin_; }
  ImVec2 viewportMax() const { return viewportMax_; }
  bool viewportHovered() const { return viewportHovered_; }

  // Rebuilds the default layout on the next draw.
  void resetLayout() { layoutBuilt_ = false; }

private:
  void buildLayout(unsigned int dockspace);

  std::vector<Panel> panels_;
  std::vector<std::pair<std::string, std::function<void()>>> menus_;
  std::function<void()> fileMenu_, toolbar_, status_, quit_;
  std::vector<std::string> controls_;
  bool layoutBuilt_ = false;
  bool showControls_ = false;
  ImVec2 viewportMin_{0, 0}, viewportMax_{0, 0};
  bool viewportHovered_ = false;
};

// Dark editor colours and rounding: call once after the ImGui context
// exists.
void applyEditorStyle();

} // namespace meridian::editor
