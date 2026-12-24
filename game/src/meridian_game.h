#pragma once

// This game as the engine runs it (app/game.h): the Napf world, its look
// (sun, haze, grade, effects) and its weather.

#include "day_clock.h"
#include "overlay.h"
#include "world.h"

#include <meridian/app/game.h>
#include <meridian/sky/weather.h>

#include <optional>
#include <string>

struct MeridianOptions : meridian::app::GameOptions {
  WorldOptions world;
  // --score-forest FILE: score the forest rule against canopy truth, exit.
  std::optional<std::filesystem::path> scoreForestPath;
  std::optional<meridian::Vec3> sunDirection;
  // Unset: nearly full, across the sky from the sun.
  std::optional<meridian::Vec3> moonDirection;
  // --hour, --day-length, --sky-place: on, it moves both, and the stars.
  DayClock day;
  // Grade file (see overlay.h) to load in any run; interactive runs also
  // load the default one.
  std::optional<std::filesystem::path> gradePath;
  // Clean: Bruneton's very clean defaults (for A/B). Unset: clear.
  std::optional<Haze> haze;
  std::optional<meridian::Bloom> bloom;
  // Horizontal field of view; unset = the grade file's, else 70.
  std::optional<float> fovDegrees;
  std::optional<meridian::Effects> effects;
  std::string weather = "fair";
  // Blends from the start weather to overcast over this many game seconds.
  std::optional<float> weatherFront;
  // Clouds grown ahead of time (Renderer::setGrownClouds): the game's skies, or
  // some that lie everywhere whatever the weather.
  std::optional<std::filesystem::path> skies;
  std::vector<std::filesystem::path> clouds;
  std::string wind; // parseWind; empty: the weather's own
  std::vector<meridian::WindSource> windSources;
};

class MeridianGame final : public meridian::app::Game {
public:
  std::unique_ptr<meridian::app::GameOptions> makeOptions() const override {
    return std::make_unique<MeridianOptions>();
  }
  bool parseOption(meridian::app::Arguments &args, const meridian::control::Registry &registry,
                   meridian::app::GameOptions &options,
                   meridian::app::RunOptions &run) const override;
  std::string_view optionHelp() const override;
  std::span<const meridian::app::ViewOption> viewOptions() const override;
  std::optional<int> runTool(const meridian::app::GameOptions &options) override;

  meridian::Camera load(meridian::app::App &app,
                        const meridian::app::GameOptions &options) override;
  void startView(meridian::app::App &app, const meridian::app::GameOptions &options) override;
  void update(meridian::app::App &app) override;
  const meridian::Lighting &lighting() const override { return lighting_; }
  float horizontalFovDegrees() const override { return gradePanel_.look().fovDegrees; }
  meridian::Effects effects() const override { return gradePanel_.effects(); }
  std::shared_ptr<const meridian::Land> land() const override { return land_; }

  void registerCommands(meridian::app::App &app) override;
  bool hasPanel(std::string_view name) const override { return name == "grade"; }
  void openPanel(std::string_view) override { gradePanel_.setVisible(true); }
  bool panelOpen() const override { return gradePanel_.visible(); }
  void handleKeys(meridian::app::App &app) override;
  void drawPanels(meridian::app::App &app) override;
  void printStats(const meridian::app::App &app) const override;
  std::vector<std::string> writeLook(const std::filesystem::path &directory) const override;

  // The G panel, which the editor docks.
  GradePanel &gradePanel() { return gradePanel_; }

private:
  void startLook(meridian::app::App &app, const MeridianOptions &options);

  std::shared_ptr<const meridian::Land> land_;
  float valleyFloorKm_ = 0.0f;
  meridian::Lighting lighting_;
  std::optional<meridian::Vec3> moon_; // MeridianOptions::moonDirection
  void placeMoon();
  DayClock day_;
  double daySeconds_ = 0.0; // the game clock's when day_ was last moved on
  void placeHeavens();
  meridian::Weather weather_{1, meridian::weatherPreset("fair")};
  std::vector<meridian::WindSource> windSources_;
  GradePanel gradePanel_{{}, {}, {}};
};
