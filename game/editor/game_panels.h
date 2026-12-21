#pragma once

#include "meridian_game.h"

#include <meridian/editor/editor_shell.h>

// What this game adds to the editor: its weather in the World menu, the
// World panel and the G panel.
void addGamePanels(meridian::editor::EditorShell &shell, meridian::app::App &app,
                   MeridianGame &game);
