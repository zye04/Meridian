#include "config.h"
#include "world.h"

#include <meridian/geometry/model.h>

#include <cstdio>
#include <stdexcept>

namespace {

void addLoneTree(meridian::Renderer &renderer, const WorldOptions::LoneTree &tree, const meridian::Heightfield &land) {
  const std::filesystem::path path = assets() / tree.path;
  if (!std::filesystem::exists(path)) {
    throw std::runtime_error("--lone-tree: no " + tree.path + " under assets/");
  }
  const meridian::Model model = meridian::loadGltf(renderer, path);
  const float y = land.heightAt(tree.x, tree.z) - 0.05f;
  for (const meridian::DrawItem &item : model.drawItems) {
    renderer.addInstance(item.mesh, meridian::translation({tree.x, y, tree.z}) * item.transform);
  }
  std::printf("Lone tree at %.2f %.2f %.2f\n", tree.x, y, tree.z);
}

} // namespace

World buildWorld(meridian::Renderer &renderer, const WorldOptions &options) {
  World world;
  world.land = meridian::Land::open(options.placePath, assets(), assets() / "cooked");
  world.forest = meridian::Forest::open(world.land, options.placePath);
  renderer.setLand(world.land, world.forest);
  if (const auto &start = world.land->place().start) {
    world.start.position = {(*start)[0], (*start)[1], (*start)[2]};
    world.start.yaw = (*start)[3];
    world.start.pitch = (*start)[4];
  }
  if (options.loneTree) {
    addLoneTree(renderer, *options.loneTree, world.land->heights());
  }
  return world;
}
