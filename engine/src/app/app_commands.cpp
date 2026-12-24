#include "app_commands.h"

#include <meridian/app/app.h>
#include <meridian/control/json_io.h>

#include <cstdio>
#include <ctime>
#include <map>

namespace meridian::app {

namespace {

using control::Layer;
using control::Result;
using Args = std::span<const std::string>;

std::string timestamp() {
  const std::time_t now = std::time(nullptr);
  char text[32];
  std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", std::localtime(&now));
  return text;
}

Result loadPreset(App &app, const std::filesystem::path &path) {
  // Live and rebuild keys become live edits; load-phase ones are staged
  // for a restart, as the inspector stages them.
  const control::Registry &registry = app.settings.registry();
  control::Stack file(app.settings.registry());
  control::readPreset(file, Layer::Preset, path);
  const auto &entries = file.entries(Layer::Preset);
  size_t staged = 0;
  for (const auto &[key, entry] : entries) {
    const control::Setting &setting = *registry.find(key);
    if (setting.spec.phase != control::Phase::Load) {
      app.settings.put(Layer::Live, key, entry.value, path.string());
    } else if (entry.value == registry.get(setting)) {
      app.settings.unstage(key);
    } else {
      app.settings.stage(key, entry.value);
      ++staged;
    }
  }
  app.settings.resolve();
  app.settingsChanged();
  return {true, "loaded " + std::to_string(entries.size()) + " setting(s) from " + path.string() +
                    (staged ? " (" + std::to_string(staged) + " staged: restart)" : "")};
}

// Everything set above the baseline (presets, command line, live edits),
// so the file reproduces this session's settings on the same baseline.
Result savePreset(App &app, const std::filesystem::path &path) {
  std::map<std::string, control::Value> values;
  for (const Layer layer : {Layer::Preset, Layer::CommandLine, Layer::Live}) {
    for (const auto &[key, entry] : app.settings.entries(layer)) {
      values[key] = entry.value;
    }
  }
  for (const auto &[key, value] : app.settings.staged()) {
    values[key] = value;
  }
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path());
  }
  control::writePreset(app.settings.registry(), values, path);
  return {true, "saved " + std::to_string(values.size()) + " setting(s) to " + path.string()};
}

Result cameraCommand(App &app, Args args) {
  Camera &camera = app.camera;
  if (args.size() == 5) {
    camera.position = {std::stof(args[0]), std::stof(args[1]), std::stof(args[2])};
    camera.yaw = std::stof(args[3]);
    camera.pitch = std::stof(args[4]);
  } else if (!args.empty()) {
    return {false, "camera takes X Y Z YAW PITCH"};
  }
  char text[160];
  std::snprintf(text, sizeof(text), "--camera %.2f %.2f %.2f %.4f %.4f", camera.position.x,
                camera.position.y, camera.position.z, camera.yaw, camera.pitch);
  return {true, text};
}

Result debugViewCommand(App &app, Args args) {
  const auto view = args.size() == 1 ? parseDebugView(args[0]) : std::nullopt;
  if (!view) {
    std::string names;
    for (uint32_t v = 0; v < uint32_t(DebugView::Count); ++v) {
      names += std::string(v ? ", " : "") + debugViewName(DebugView(v));
    }
    return {false, "debug-view takes " + names};
  }
  app.renderer.setDebugView(*view);
  return {true, std::string("debug view ") + debugViewName(*view)};
}

Result timeCommand(App &app, Args args) {
  if (!args.empty() && args[0] == "freeze") {
    app.clock.frozen = true;
  } else if (!args.empty() && args[0] == "run") {
    app.clock.frozen = false;
  } else if (!args.empty()) {
    app.clock.seconds = std::stod(args[0]);
  }
  char text[96];
  std::snprintf(text, sizeof(text), "game time %.1f s%s", app.clock.seconds,
                app.clock.frozen ? " (frozen)" : "");
  return {true, text};
}

Result selectCommand(App &app, Args args) {
  if (args.size() != 0 && args.size() != 2) {
    return {false, "select takes X Y (render pixels) or nothing"};
  }
  const uint32_t width = app.renderer.renderWidth(), height = app.renderer.renderHeight();
  const uint32_t x = args.empty() ? width / 2 : uint32_t(std::stoul(args[0]));
  const uint32_t y = args.empty() ? height / 2 : uint32_t(std::stoul(args[1]));
  if (x >= width || y >= height) {
    return {false, "select: outside the render"};
  }
  app.select(x, y);
  return {true, "selecting after the next frame"};
}

Result filterCommand(App &app, Args args) {
  if (args.size() == 1 && args[0] == "clear") {
    app.renderer.setDebugFilter({});
    return {true, "filter cleared"};
  }
  if (args.size() != 3 || (args[0] != "solo" && args[0] != "hide") ||
      (args[1] != "instance" && args[1] != "material")) {
    return {false, "filter takes solo|hide instance|material ID, or clear"};
  }
  app.renderer.setDebugFilter({args[0] == "solo" ? DebugFilterMode::Solo : DebugFilterMode::Hide,
                               args[1] == "material", uint32_t(std::stoul(args[2]))});
  return {true, "filter " + args[0] + " " + args[1] + " " + args[2]};
}

} // namespace

void addAppCommands(App &app) {
  control::Commands &commands = app.commands;
  control::addSettingsCommands(commands, app.settings, [&app] { app.settingsChanged(); });
  commands.add({"load-preset", "FILE", "applies a preset file as live edits", [&app](Args args) {
                  return args.size() == 1 ? loadPreset(app, args[0])
                                          : Result{false, "load-preset takes FILE"};
                }});
  commands.add({"save-preset", "[FILE]",
                "writes every setting set above the baseline (default presets/session-TIME.json)",
                [&app](Args args) {
                  return savePreset(app, args.empty() ? app.presetDirectory /
                                                            ("session-" + timestamp() + ".json")
                                                      : std::filesystem::path(args[0]));
                }});
  commands.add({"camera", "[X Y Z YAW PITCH]", "prints or sets the camera (as --camera)",
                [&app](Args args) { return cameraCommand(app, args); }});
  commands.add({"debug-view", "NAME", "switches the debug view (none, base-color, lod, ...)",
                [&app](Args args) { return debugViewCommand(app, args); }});
  commands.add({"capture", "[FILE.png]", "saves the next frame (default meridian-TIME.png)",
                [&app](Args args) {
                  const std::filesystem::path path =
                      args.empty() ? std::filesystem::path("meridian-" + timestamp() + ".png")
                                   : std::filesystem::path(args[0]);
                  app.renderer.requestCapture(path);
                  return Result{true, "capturing the next frame to " + path.string()};
                }});
  commands.add({"time", "[SECONDS | freeze | run]", "the game clock (wind, clouds, weather)",
                [&app](Args args) { return timeCommand(app, args); }});
  commands.add({"push", "[KG_M/S]", "pushes the stone in the middle of the picture, up to 30 m off (default 400, a strong shove); E", [&app](Args args) {
                  World *world = app.world();
                  if (!world) {
                    return Result{false, "nothing can move here"};
                  }
                  const float impulse = args.empty() ? 400.0f : std::stof(args[0]);
                  const bool pushed = world->push(Point(app.camera.position), app.camera.forward() * 30.0f, impulse);
                  return Result{pushed, pushed ? std::to_string(world->moving()) + " stones move" : "no stone there"};
                }});
  commands.add({"memory", "", "whose the GPU's memory is, in MiB", [&app](Args) {
                  std::string text;
                  double sum = 0;
                  for (const MemoryShare &share : app.renderer.memoryShares()) {
                    char line[96];
                    std::snprintf(line, sizeof(line), "%8.0f  %s\n", share.mib, share.owner.c_str());
                    text += line;
                    sum += share.mib;
                  }
                  char line[48];
                  std::snprintf(line, sizeof(line), "%8.0f  in all", sum);
                  return Result{true, text + line};
                }});
  commands.add({"reload-shaders", "",
                "compiles and swaps in edited shaders (happens on every save by itself)",
                [&app](Args) {
                  app.reloadShaders();
                  return Result{true, "compiling shaders"};
                }});
  commands.add({"restart", "", "starts again with every live edit and staged change",
                [&app](Args) {
                  app.requestRestart();
                  return Result{true, "restarting after this frame"};
                }});
  commands.add({"select", "[X Y]",
                "selects what a render pixel shows (default the centre), as a click does",
                [&app](Args args) { return selectCommand(app, args); }});
  commands.add({"filter", "solo|hide instance|material ID | clear",
                "solo or hide one instance or material (as F8 and the Details panel do)",
                [&app](Args args) { return filterCommand(app, args); }});
  commands.add({"quit", "", "closes the game", [&app](Args) {
                  app.window.close();
                  return Result{true, "bye"};
                }});
}

} // namespace meridian::app
