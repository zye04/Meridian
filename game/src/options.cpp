#include "config.h"
#include "meridian_game.h"

#include <meridian/app/run_options.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace app = meridian::app;
namespace ctl = meridian::control;

namespace {

std::filesystem::path placeFile(const std::string &name) {
  const std::filesystem::path place = name;
  const std::filesystem::path file = place.extension() == ".json" ? place : content() / "places" / (name + ".json");
  if (!std::filesystem::exists(file)) {
    throw std::runtime_error("--place: there is no " + file.string());
  }
  return file;
}

// --effects name=value,...: changes to `e` of the effects not in the registry yet. Keys that
// are registered settings (e.g. cloud-base-light) go to `registered`
// instead, in order, and reach the renderer through the settings stack.
meridian::Effects parseEffects(const std::string &text, const ctl::Registry &registry,
                               std::vector<app::CliSetting> &registered, meridian::Effects e) {
  size_t begin = 0;
  while (begin < text.size()) {
    size_t end = text.find(',', begin);
    end = end == std::string::npos ? text.size() : end;
    const std::string item = text.substr(begin, end - begin);
    begin = end + 1;
    const size_t eq = item.find('=');
    if (eq == std::string::npos) {
      throw std::runtime_error("--effects takes name=value,... (got " + item + ")");
    }
    const std::string name = item.substr(0, eq);
    if (const ctl::Setting *setting = registry.findLegacyEffect(name)) {
      std::string value = item.substr(eq + 1);
      if (setting->type == ctl::Type::Bool) { // --effects bools were any number, on when != 0
        value = std::stof(value) != 0.0f ? "on" : "off";
      }
      registered.push_back({std::string(setting->spec.key), value, "--effects " + name});
      continue;
    }
    const float value = std::stof(item.substr(eq + 1));
    if (!std::isfinite(value)) {
      throw std::runtime_error("--effects: " + name + " needs a finite value");
    }
    if (name == "bloom") e.bloom = value != 0.0f;
    else if (name == "cloud-outline") e.cloudOutline = value;
    else if (name == "cloud-footprint") e.cloudFootprint = value != 0.0f;
    else if (name == "cloud-cirrus") e.cloudCirrusBreakup = value;
    else if (name == "cloud-flat-base") e.cloudFlatBase = value;
    else if (name == "cloud-sun-march") e.cloudSunMarch = value != 0.0f;
    else if (name == "cloud-forward-diffuse") e.cloudForwardDiffuse = value;
    else if (name == "cloud-cirrus-veil") e.cloudCirrusVeil = value;
    else if (name == "cloud-cells") e.cloudCells = static_cast<int>(value);
    else if (name == "cloud-shadow") e.cloudShadowStrength = value;
    else if (name == "aerial-distance") e.aerialDistanceScale = value;
    else if (name == "taa-stable") e.stableTaa = value != 0.0f;
    else if (name == "exposure-shade") e.exposureShade = value;
    else throw std::runtime_error("--effects: unknown effect " + name);
  }
  return e;
}

// --effects and the named looks replace the registered ones an earlier flag gave.
void dropEffectSettings(app::RunOptions &run) {
  std::erase_if(run.settings, [](const app::CliSetting &entry) {
    return entry.origin.starts_with("--effects");
  });
}

} // namespace

std::unique_ptr<app::GameOptions> MeridianGame::makeOptions() const {
  auto options = std::make_unique<MeridianOptions>();
  options->world.placePath = placeFile("maroon-bells");
  return options;
}

bool MeridianGame::parseOption(app::Arguments &args, const ctl::Registry &registry,
                               app::GameOptions &base, app::RunOptions &run) const {
  auto &options = static_cast<MeridianOptions &>(base);
  WorldOptions &world = options.world;
  const std::string &arg = args.flag();
  if (arg == "--sun") {
    options.sunDirection = meridian::normalize({args.number(), args.number(), args.number()});
    options.day.on = false; // of the two, the last
  } else if (arg == "--hour") {
    options.day.on = true;
    options.day.hour = args.number();
    if (!(options.day.hour >= 0.0)) {
      throw std::runtime_error("--hour takes an hour from 0");
    }
  } else if (arg == "--day-length") {
    options.day.minutes = args.number();
    if (!(options.day.minutes >= 0.0f)) {
      throw std::runtime_error("--day-length takes minutes, 0 for a day that stands still");
    }
  } else if (arg == "--sky-place") {
    options.day.place.latitude = args.number();
    options.day.place.dayOfYear = args.number();
    options.day.place.moonAge = args.number();
  } else if (arg == "--moon") {
    options.moonDirection = meridian::normalize({args.number(), args.number(), args.number()});
  } else if (arg == "--grade") {
    options.gradePath = args.text();
  } else if (arg == "--haze") {
    options.haze = static_cast<Haze>(args.choice({"clean", "summer", "summer-hazy", "clear", "fair"}));
  } else if (arg == "--fov") {
    const float fov = args.number();
    if (!(fov > 30.0f && fov < 150.0f)) {
      throw std::runtime_error("--fov takes degrees (horizontal) between 30 and 150");
    }
    options.fovDegrees = fov;
  } else if (arg == "--bloom") {
    options.bloom = meridian::Bloom{args.number(), args.number()};
  } else if (arg == "--effects") {
    dropEffectSettings(run);
    options.effects = parseEffects(args.text(), registry, run.settings, options.effects.value_or(meridian::Effects{}));
  } else if (arg == "--weather") {
    options.weather = args.text();
    meridian::weatherPreset(options.weather); // throws on an unknown name, before anything loads
  } else if (arg == "--skies") {
    options.skies = args.text();
  } else if (arg == "--cloud-volume") {
    options.clouds.push_back(args.text());
  } else if (arg == "--wind") {
    options.wind = args.text();
    meridian::parseWind(options.wind, {});
  } else if (arg == "--wind-source") {
    options.windSources.push_back(meridian::parseWindSource(args.text()));
  } else if (arg == "--weather-front") {
    options.weatherFront = args.number();
  } else if (arg == "--place") {
    world.placePath = placeFile(args.text());
  } else if (arg == "--lone-tree") {
    const std::string path = args.text();
    const float x = args.number();
    world.loneTree = WorldOptions::LoneTree{path, x, args.number()};
  } else {
    return false;
  }
  return true;
}

std::string_view MeridianGame::optionHelp() const {
  return "--sun x y z, --moon x y z, --hour H, --day-length minutes, --sky-place latitude day-of-year moon-age, --grade file.json, --haze clear|clean|fair|summer|summer-hazy, --fov degrees, "
         "--bloom intensity scatter, --effects name=value,..., "
         "--weather clear|fair|scattered|broken|overcast|storm, --weather-front seconds, "
         "--skies FILE.json, --cloud-volume PATH, --wind SPEED[,FROM[,GUSTINESS]], "
         "--wind-source X,Y,Z,RADIUS,OUTWARD[,SWIRL], "
         "--place name|file.json, --lone-tree path x z";
}

std::span<const app::ViewOption> MeridianGame::viewOptions() const {
  static constexpr app::ViewOption kOptions[] = {
      {"--sun", 3, true}, {"--moon", 3, true}, {"--hour", 1}, {"--day-length", 1}, {"--sky-place", 3}, {"--grade", 1, true}, {"--haze", 1},    {"--fov", 1},
      {"--bloom", 2},     {"--effects", 1},     {"--weather", 1}, {"--weather-front", 1}, {"--wind", 1}};
  return kOptions;
}
