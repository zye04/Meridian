#pragma once

#include <meridian/app/app.h>

#include <filesystem>

// How both programs, the game and the editor, start this game.
meridian::app::AppConfig appConfig();

// Where this game's assets are (core/files.h: beside the program, else where it was built).
const std::filesystem::path &assets();
// And its text: places, kinds, rocks (content/README.md).
const std::filesystem::path &content();
