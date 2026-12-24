#pragma once

// The world of the game: a place of content/places. Built once, at load.

#include <meridian/core/camera.h>
#include <meridian/renderer/renderer.h>
#include <meridian/forest/forest.h>
#include <meridian/terrain/land.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

struct WorldOptions {
  // --place NAME|FILE.json: a place of content/places; the valley unless another is named.
  std::filesystem::path placePath;
  // --lone-tree PATH X Z: one model from assets/ on the ground, to look at.
  struct LoneTree {
    std::string path;
    float x, z;
  };
  std::optional<LoneTree> loneTree;
};

struct World {
  std::shared_ptr<const meridian::Land> land;
  std::shared_ptr<const meridian::Forest> forest; // none: a place without trees
  meridian::Camera start;
};

// Loads everything into the renderer.
World buildWorld(meridian::Renderer &renderer, const WorldOptions &options);
