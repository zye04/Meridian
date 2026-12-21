// The Meridian editor around this game: the engine's editor
// (meridian/editor/) with the game's own panels.

#include "config.h"
#include "game_panels.h"
#include "meridian_game.h"

#include <meridian/editor/editor_shell.h>

int main(int argc, char **argv) {
  MeridianGame game;
  meridian::editor::EditorShell editor(
      [&](meridian::editor::EditorShell &shell, meridian::app::App &app) {
        addGamePanels(shell, app, game);
      });
  meridian::app::AppConfig config = appConfig();
  config.title = "Meridian Editor";
  return meridian::app::runApp(argc, argv, game, config, &editor);
}
