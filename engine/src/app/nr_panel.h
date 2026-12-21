#pragma once

#include <meridian/core/window.h>

#include <map>
#include <string>

namespace meridian::app {

// N opens the panel: the settings of DLSS5VKLayer's neural rendering helper
// (a look reference outside the engine, decisions.md "Neural rendering as a
// look reference"). It talks to the helper only through its dlssnr-shmctl
// tool, and says so when the helper is not running.
class NrPanel {
public:
  bool visible() const { return visible_; }
  // N toggles, unless a text field is being edited. Once per frame.
  void handleToggle(const Window &window);
  void setVisible(bool visible);
  // Issues the widgets (after Renderer::beginOverlay).
  void draw();

private:
  void refresh();
  void set(const char *key, float value);

  std::string shm_;
  std::map<std::string, float, std::less<>> values_;
  bool visible_ = false;
  bool nWasDown_ = false;
};

} // namespace meridian::app
