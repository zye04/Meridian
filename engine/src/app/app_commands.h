#pragma once

namespace meridian::app {

class App;

// The commands every game has: the settings (control/commands.h), presets,
// the camera, debug views, captures, the clock, the selection, restart and
// quit. The editor's console runs them.
void addAppCommands(App &app);

} // namespace meridian::app
