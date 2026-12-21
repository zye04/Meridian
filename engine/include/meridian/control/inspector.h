#pragma once

// The settings inspector: an ImGui window built from the registry, one
// widget per setting, grouped by domain. Edits go into the stack's Live
// layer (Load-phase edits are staged for a restart instead) and print as
// the `set key=value` command they are equivalent to, so what is done by
// hand can be repeated as text.

#include <meridian/control/settings.h>

#include <string>
#include <vector>

namespace meridian::control {

struct InspectorResult {
  // A Live or Rebuild value changed: resolve the stack and apply it before
  // the next frame.
  bool changed = false;
  // "Restart with these settings" was pressed.
  bool restart = false;
  // Committed edits, as commands ("set shadows.cascade-blend=0.3"); a
  // slider commits when it is released.
  std::vector<std::string> commands;
};

class Inspector {
public:
  // Call between beginOverlay and draw. `open` is the window's close box.
  InspectorResult draw(Stack &stack, bool *open);
  // The contents only, inside a window someone else began (the editor's
  // Settings panel).
  InspectorResult drawContents(Stack &stack);

private:
  char filter_[128] = {};
};

} // namespace meridian::control
