#include "config.h"
#include "meridian_game.h"

#include <meridian/app/run_options.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace app = meridian::app;
namespace ctl = meridian::control;

namespace {

// What the owner has judged in motion and approved, sky and light. It lived in a start script once,
// and another script that didn't repeat it brought back faults long mended (2026-12-24). So
// it is here, and flags only change it.
meridian::Effects approvedEffects() {
  meridian::Effects e;
  e.cloudShadowStrength = 0.6f;
  e.cloudFootprint = true;
  e.cloudCells = 2;
  e.cloudCirrusBreakup = 1.0f;
  e.cloudCirrusVeil = 1.0f;
  e.cloudSunMarch = true; // no contour lines in clouds towards the sun
  e.shadeLight = true;
  e.farMatte = true;
  e.groundCanopy = true;
  e.exposureShade = 1.0f;
  return e;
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
    if (name == "pom") e.parallax = value != 0.0f;
    else if (name == "pom-depth") e.parallaxDepth = value;
    else if (name == "pom-shadow") e.parallaxSelfShadow = value != 0.0f;
    else if (name == "terrain-detail") e.terrainDetail = value != 0.0f;
    else if (name == "sward") e.sward = value != 0.0f;
    else if (name == "canopy") e.swardCanopy = value != 0.0f;
    else if (name == "micro") e.microShadows = value != 0.0f;
    else if (name == "micro-strength") e.microShadowStrength = value;
    else if (name == "contact") e.contactShadows = value != 0.0f;
    else if (name == "contact-length") e.contactLength = value;
    else if (name == "bloom") e.bloom = value != 0.0f;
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
    else if (name == "cutout-bias") e.cutoutMipBias = value;
    else if (name == "gi-clumping") e.giCanopyClumping = value;
    else if (name == "taa-stable") e.stableTaa = value != 0.0f;
    else if (name == "shade-light") e.shadeLight = value != 0.0f;
    else if (name == "patches") e.forestPatches = value != 0.0f;
    else if (name == "far-matte") e.farMatte = value != 0.0f;
    else if (name == "ground-canopy") e.groundCanopy = value != 0.0f;
    else if (name == "exposure-shade") e.exposureShade = value;
    else if (name == "grass") e.grass = value != 0.0f;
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

meridian::Vec3 tint(app::Arguments &args) {
  const meridian::Vec3 value{args.number(), args.number(), args.number()};
  for (const float c : {value.x, value.y, value.z}) {
    if (!(c >= 0.0f && c <= 4.0f)) {
      throw std::runtime_error(args.flag() + " takes three multipliers in 0..4");
    }
  }
  return value;
}

// A named look: sets these flags where it stands, so later ones win.
void applyNamedLook(bool shadePick, MeridianOptions &options, app::RunOptions &run) {
  options.world.forestClearings = true;
  // clearings wears the game's own grade (kStartingGrade). clearings-shade keeps
  // the file it was judged with, from the source tree's tools/, lexically beside
  // assets/ (which a worktree links to another checkout, so "assets/.." would
  // leave this one).
  if (shadePick) {
    options.gradePath = assets().parent_path() / "tools" /
                        "grades" / "clearings-shade-c12-2026-12-02.json";
  }
  options.haze = Haze::Fair;
  meridian::Effects effects = approvedEffects();
  if (shadePick) {
    effects.aerialDistanceScale = 0.5f;
  }
  dropEffectSettings(run);
  options.effects = effects;
  options.world.swardTint = {2.4f, 1.9f, 0.8f};
  options.world.forestPicks = ForestPicks::Domes;
  run.shadeLight = true;
  run.voxelLeafAmbient = meridian::Renderer::VoxelLeafAmbient::Crown;
  run.crownFill = meridian::Renderer::CrownFill::On;
  run.voxelSelfShadow = app::kVoxelCrownLightSelfShadow;
}

std::string treePalette(const std::string &name) {
  if (name == "none") {
    return {};
  }
  // A named palette must exist: only the built-in default falls back
  // quietly (a checkout without the palette cook).
  std::string looked;
  bool found = false;
  for (const char *species : {"blackalder", "europeanbeech", "europeanhornbeam"}) {
    const auto dir = assets() / "source/megascans" /
                     (std::string(species) + "-" + name);
    found = found || std::filesystem::is_directory(dir);
    looked += "\n  " + dir.string();
  }
  if (!found) {
    throw std::runtime_error("--tree-palette " + name + ": no palette cook, looked for" + looked);
  }
  return name;
}

} // namespace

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
  } else if (arg == "--look") {
    applyNamedLook(args.choice({"clearings", "clearings-shade"}) == 1, options, run);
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
  } else if (arg == "--terrain") {
    world.terrainPath = args.text();
  } else if (arg == "--place") {
    const std::filesystem::path place = args.text();
    world.placePath = place.extension() == ".json" ? place : content() / "places" / (place.string() + ".json");
    if (!std::filesystem::exists(*world.placePath)) {
      throw std::runtime_error("--place: there is no " + world.placePath->string());
    }
    run.settings.push_back({"renderer.path-tracing", "on", "--place"}); // later flags win, here and below
    options.effects = approvedEffects();
    options.haze = Haze::Fair;
    run.shadeLight = true;
  } else if (arg == "--lone-tree") {
    const std::string path = args.text();
    const float x = args.number();
    world.loneTree = WorldOptions::LoneTree{path, x, args.number()};
  } else if (arg == "--forest-picks") {
    world.forestPicks = static_cast<ForestPicks>(args.choice({"all", "open", "domes"}));
  } else if (arg == "--forest-footprint") {
    world.forestFootprint = args.number();
    // Below 1 m the dither pattern's point count ((64 / footprint)^2) explodes.
    if (!(world.forestFootprint >= 1.0f && world.forestFootprint <= 64.0f)) {
      throw std::runtime_error("--forest-footprint takes meters in 1..64");
    }
  } else if (arg == "--forest-rule") {
    world.forestClearings = args.choice({"real", "clearings"}) == 1;
  } else if (arg == "--plant") {
    world.plant = args.text();
  } else if (arg == "--plant-variants") {
    world.plantVariants = true;
  } else if (arg == "--tree-palette") {
    world.treePalette = treePalette(args.text());
  } else if (arg == "--grass-trunk") {
    world.grassTrunk = args.onOff();
  } else if (arg == "--grass-banks") {
    world.grassBanks = args.onOff();
  } else if (arg == "--sward-tint") {
    world.swardTint = tint(args);
  } else if (arg == "--grass-tint") {
    world.grassTint = tint(args);
  } else if (arg == "--grass") {
    world.grass = args.choice({"off", "blades"}) == 1;
  } else if (arg == "--score-forest") {
    options.scoreForestPath = args.text();
  } else if (arg == "--trees") {
    world.trees = true;
  } else if (arg == "--scatter") {
    world.scatter = args.integer();
  } else if (arg == "--placement") {
    world.placement = args.onOff();
  } else if (arg == "--far-sward") {
    world.farSward = args.onOff();
  } else if (arg == "--rocks") {
    world.rocks = args.onOff();
  } else if (arg == "--ground-cover") {
    world.groundCover = args.onOff();
  } else if (arg == "--streamed") {
    world.streamed = args.onOff();
  } else if (arg == "--far-field") {
    world.farField = args.onOff();
  } else {
    return false;
  }
  return true;
}

std::string_view MeridianGame::optionHelp() const {
  return "--sun x y z, --moon x y z, --hour H, --day-length minutes, --sky-place latitude day-of-year moon-age, --grade file.json, --haze clear|clean|fair|summer|summer-hazy, --fov degrees, "
         "--bloom intensity scatter, --effects name=value,..., --look clearings|clearings-shade, "
         "--weather clear|fair|scattered|broken|overcast|storm, --weather-front seconds, "
         "--skies FILE.json, --cloud-volume PATH, --wind SPEED[,FROM[,GUSTINESS]], "
         "--wind-source X,Y,Z,RADIUS,OUTWARD[,SWIRL], "
         "--terrain file.height, --trees, --tree-palette name|none, --plant file.gltf, --plant-variants, "
         "--forest-picks all|open|domes, --forest-rule real|clearings, --forest-footprint m, "
         "--place name|file.json, --lone-tree path x z, --scatter n, --placement on|off, --streamed on|off, "
         "--far-sward on|off, --far-field on|off, --rocks on|off, --ground-cover on|off, "
         "--grass off|blades, --grass-tint r g b, --sward-tint r g b, --grass-trunk off|on, "
         "--grass-banks off|on, --score-forest file";
}

std::span<const app::ViewOption> MeridianGame::viewOptions() const {
  static constexpr app::ViewOption kOptions[] = {
      {"--sun", 3, true}, {"--moon", 3, true}, {"--hour", 1}, {"--day-length", 1}, {"--sky-place", 3}, {"--grade", 1, true}, {"--haze", 1},    {"--fov", 1},
      {"--bloom", 2},     {"--effects", 1},     {"--weather", 1}, {"--weather-front", 1}, {"--wind", 1}};
  return kOptions;
}
