// The game. The editor around the same game is game/editor/main.cpp.

#include "config.h"
#include "meridian_game.h"

int main(int argc, char **argv) {
  MeridianGame game;
  return meridian::app::runApp(argc, argv, game, appConfig());
}
