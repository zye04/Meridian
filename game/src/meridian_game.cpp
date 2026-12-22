#include "meridian_game.h"

#include <meridian/app/app.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace app = meridian::app;
namespace ctl = meridian::control;

namespace {

// The game's look: a camera's curve, so clouds keep their shading (AgX brought
// them all close to one white), the blacks pulled down to where AgX had them in
// the forest, and the sky's blue turned back from violet, which the curve leaves
// it at. docs/history/designs/2026-12-22-sky-from-physics.md has the numbers;
// tools/grades/camera-2026-12-22.json is the same as a file.
const meridian::Grade kStartingGrade{
    .slope = {1.008f, 1.008f, 1.008f},
    .offset = {-0.008f, -0.008f, -0.008f},
    .saturation = 1.2f,
    .blues = {.hueShiftDegrees = -10.0f, .saturation = 1.0f},
    .straight = 0.65f,
    .hueHold = 0.6f};

} // namespace

std::optional<int> MeridianGame::runTool(const app::GameOptions &base) {
  const auto &options = static_cast<const MeridianOptions &>(base);
  if (!options.scoreForestPath) {
    return std::nullopt;
  }
  return scoreForest(options.world, *options.scoreForestPath);
}

meridian::Camera MeridianGame::load(app::App &app, const app::GameOptions &options) {
  const auto &own = static_cast<const MeridianOptions &>(options);
  World world = buildWorld(app.renderer, own.world);
  std::vector<meridian::CloudFamily> clouds;
  if (own.skies && own.clouds.empty()) { // clouds named one by one replace the weather's
    clouds = meridian::loadCloudFamilies(*own.skies);
  }
  for (const std::filesystem::path &path : own.clouds) {
    clouds.push_back({meridian::CloudHeight::Low, {{path, 1.0f}}, true});
  }
  if (!clouds.empty()) {
    app.renderer.setGrownClouds(clouds);
  }
  terrain_ = std::move(world.terrain);
  valleyFloorKm_ = valleyFloorKm(terrain_);
  return world.start;
}

void MeridianGame::startView(app::App &app, const app::GameOptions &base) {
  const auto &options = static_cast<const MeridianOptions &>(base);
  startLook(app, options);
  day_ = options.day;
  daySeconds_ = app.clock.seconds;
  placeHeavens();
  meridian::WeatherState start = meridian::weatherPreset(options.weather);
  if (!options.wind.empty()) {
    start.wind = meridian::parseWind(options.wind, start.wind);
  }
  weather_ = meridian::Weather(1, start);
  windSources_ = options.windSources;
  if (options.weatherFront) {
    weather_.setTarget(meridian::weatherPreset("overcast"), *options.weatherFront);
  }
}

// The command line and the defaults are the built-in look; the grade file
// (interactive runs and --grade) overrides it, except for what the command
// line gives.
void MeridianGame::startLook(app::App &app, const MeridianOptions &options) {
  Look builtIn = lookWithSun(options.sunDirection.value_or(meridian::Lighting{}.sunDirection),
                             options.haze.value_or(Haze::Clear));
  builtIn.grade = kStartingGrade;
  builtIn.fovDegrees = options.fovDegrees.value_or(builtIn.fovDegrees);
  builtIn.bloom = options.bloom.value_or(meridian::Bloom{});
  builtIn.effects = options.effects.value_or(meridian::Effects{});

  const std::filesystem::path path = options.gradePath.value_or(defaultLookPath());
  std::optional<Look> loaded;
  if (options.gradePath || app.interactive) {
    loaded = loadLook(path, builtIn);
    if (!loaded && options.gradePath) {
      throw std::runtime_error("cannot read grade file " + path.string());
    }
  }
  Look look = loaded.value_or(builtIn);
  if (options.sunDirection) {
    look.sunAzimuthDegrees = builtIn.sunAzimuthDegrees;
    look.sunElevationDegrees = builtIn.sunElevationDegrees;
  }
  look.haze = options.haze.value_or(look.haze);
  look.fovDegrees = options.fovDegrees.value_or(look.fovDegrees);
  look.bloom = options.bloom.value_or(look.bloom);
  look.effects = options.effects.value_or(look.effects);

  lighting_ = {};
  if (options.sunDirection) { // as given, not through the panel's angles
    lighting_.sunDirection = *options.sunDirection;
  } else if (loaded) {
    lighting_.sunDirection = sunDirection(look.sunAzimuthDegrees, look.sunElevationDegrees);
  }
  moon_ = options.moonDirection;
  placeMoon();
  lighting_.atmosphere = atmosphereFor(look.haze, valleyFloorKm_);
  app.renderer.setBloom(look.bloom);
  app.renderer.setGrade(look.grade);

  // The grade file's registered effects (sky.cloud-base-light) are the
  // settings' user layer: under presets and the command line, and unused
  // when --effects is given, as the file's effects were.
  app.settings.clear(ctl::Layer::User);
  if (loaded && !options.effects) {
    std::ifstream file(path);
    std::stringstream text;
    text << file.rdbuf();
    if (const auto value = meridian::jsonNumber(text.str(), "effectCloudBaseLight")) {
      try {
        app.settings.put(ctl::Layer::User, "sky.cloud-base-light", *value, path.string());
      } catch (const std::invalid_argument &error) {
        std::fprintf(stderr, "%s: %s (ignored)\n", path.c_str(), error.what());
      }
    }
  }
  gradePanel_ = GradePanel(builtIn, look, path);
}

void MeridianGame::update(app::App &app) {
  day_.advance(app.clock.seconds - daySeconds_);
  daySeconds_ = app.clock.seconds;
  placeHeavens();
  weather_.update(app.clock.seconds);
  app.renderer.setWeather(weather_);
  app.renderer.setWindSources(windSources_);
}

void MeridianGame::registerCommands(app::App &app) {
  app.commands.add(
      {"hour", "[HOUR] [MINUTES]",
       "puts the sun, the moon and the stars where they stand at that hour; and a day takes "
       "that many minutes (0: it stands still)",
       [this](std::span<const std::string> args) {
         if (!args.empty()) {
           const double hour = std::stod(args[0]);
           const float minutes = args.size() > 1 ? std::stof(args[1]) : day_.minutes;
           if (!(hour >= 0.0 && minutes >= 0.0f)) {
             return ctl::Result{false, "hour takes an hour and minutes, neither below 0"};
           }
           day_.on = true;
           day_.hour = hour;
           day_.minutes = minutes;
         }
         char text[96];
         const double hour = std::fmod(day_.hour, 24.0);
         std::snprintf(text, sizeof(text), "%s %02d:%02d, a day takes %.0f minutes",
                       day_.on ? "it is" : "the clock is off; it would be", static_cast<int>(hour),
                       static_cast<int>(std::fmod(hour * 60.0, 60.0)), static_cast<double>(day_.minutes));
         return ctl::Result{true, text};
       }});
  app.commands.add(
      {"weather", "PRESET [SECONDS]",
       "blends to clear, fair, scattered, broken, overcast or storm (default over 20 s)",
       [this](std::span<const std::string> args) {
         if (args.empty() || std::find(std::begin(meridian::kWeatherPresets), std::end(meridian::kWeatherPresets),
                                       args[0]) == std::end(meridian::kWeatherPresets)) {
           return ctl::Result{false, "weather takes clear, fair, scattered, broken, "
                                     "overcast or storm, and seconds"};
         }
         const float seconds = args.size() > 1 ? std::stof(args[1]) : 20.0f;
         if (!(seconds > 0.0f)) {
           return ctl::Result{false, "weather: seconds must be > 0"};
         }
         weather_.setTarget(meridian::weatherPreset(args[0]), seconds);
         return ctl::Result{true, "weather -> " + args[0] + " over " + std::to_string(seconds) +
                                      " game s"};
       }});
  app.commands.add(
      {"wind-source", "[X,Y,Z,RADIUS,OUTWARD[,SWIRL]]",
       "adds air blown out of or around a point (m, m/s); nothing: removes them all",
       [this](std::span<const std::string> args) {
         try {
           if (args.empty()) {
             windSources_.clear();
           } else {
             windSources_.push_back(meridian::parseWindSource(args[0]));
           }
         } catch (const std::invalid_argument &error) {
           return ctl::Result{false, error.what()};
         }
         return ctl::Result{true, std::to_string(windSources_.size()) + " wind sources"};
       }});
  app.commands.add(
      {"wind", "SPEED[,FROM[,GUSTINESS]] [SECONDS]",
       "blends the wind to m/s at 10 m, degrees it comes from, 0..1 (default over 5 s)",
       [this](std::span<const std::string> args) {
         const float seconds = args.size() > 1 ? std::stof(args[1]) : 5.0f;
         if (args.empty() || !(seconds > 0.0f)) {
           return ctl::Result{false, "wind takes SPEED[,FROM[,GUSTINESS]] and seconds"};
         }
         meridian::WeatherState target = weather_.current();
         try {
           target.wind = meridian::parseWind(args[0], target.wind);
         } catch (const std::invalid_argument &error) {
           return ctl::Result{false, error.what()};
         }
         weather_.setTarget(target, seconds);
         return ctl::Result{true, "wind -> " + args[0]};
       }});
}

void MeridianGame::placeHeavens() {
  if (!day_.on) {
    return;
  }
  const meridian::Heavens heavens = day_.heavens();
  lighting_.sunDirection = heavens.sun;
  lighting_.moon.direction = moon_.value_or(heavens.moon);
  lighting_.night.pole = heavens.pole;
  lighting_.night.turn = heavens.turn;
}

void MeridianGame::placeMoon() {
  // Its path is tilted against the sun's, so a full one isn't quite opposite.
  const meridian::Vec3 sun = lighting_.sunDirection;
  lighting_.moon.direction =
      moon_.value_or(meridian::normalize({-sun.x + 0.1f, -sun.y + 0.1f, -sun.z}));
}

void MeridianGame::handleKeys(app::App &app) { gradePanel_.handleToggle(app.window); }

void MeridianGame::drawPanels(app::App &app) {
  const GradePanel::Changes changes = gradePanel_.draw(day_);
  if (changes.grade) {
    app.renderer.setGrade(gradePanel_.grade());
  }
  if (changes.lighting) {
    lighting_.sunDirection = sunDirection(gradePanel_.look().sunAzimuthDegrees,
                                          gradePanel_.look().sunElevationDegrees);
    placeMoon();
    lighting_.atmosphere = atmosphereFor(gradePanel_.look().haze, valleyFloorKm_);
  }
  if (changes.effects) {
    app.settingsChanged();
  }
  if (changes.bloom) {
    app.renderer.setBloom(gradePanel_.look().bloom);
  }
}

void MeridianGame::printStats(const app::App &app) const {
  // Wind as reported in meteorology: where it comes from, clockwise from
  // north (-z).
  const meridian::WeatherState here = weather_.stateAt(app.camera.position);
  const meridian::Vec3 toward = here.wind.direction;
  const float from =
      std::fmod(std::atan2(-toward.x, toward.z) * 180.0f / 3.14159265f + 360.0f, 360.0f);
  std::printf("Weather at the camera: coverage %.2f, type %.2f, wind %.1f m/s from "
              "%.0f deg, gustiness %.2f (game time %.0f s)\n",
              here.coverage, here.type, here.wind.speed10m, from, here.wind.gustiness,
              app.clock.seconds);
  const meridian::Vec3 local = app.renderer.windAt(app.camera.position);
  std::printf("Wind right at the camera: %.3f %.3f %.3f m/s\n", local.x, local.y, local.z);
}

std::vector<std::string> MeridianGame::writeLook(const std::filesystem::path &directory) const {
  const std::filesystem::path path = directory / "look.json";
  std::ofstream(path) << lookToJson(gradePanel_.look());
  std::vector<std::string> flags{"--sun"};
  const meridian::Vec3 sun = lighting_.sunDirection;
  for (const float c : {sun.x, sun.y, sun.z}) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.9g", c);
    flags.emplace_back(text);
  }
  flags.emplace_back("--grade");
  flags.push_back(path.string());
  return flags;
}
