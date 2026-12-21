#include "report.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <string_view>

namespace meridian::app {

namespace {

// Options that a report replaces (pose, run control) or that
// don't affect the image, with their value counts. The game's are its
// ViewOptions with fromLook.
const std::map<std::string_view, int> kDroppedOptions = {
    {"--camera", 5},          {"--camera-velocity", 3},
    {"--camera-angular-velocity", 2}, {"--camera-yaw-rate", 1},
    {"--overlay", 1},         {"--benchmark", 2},     {"--route", 1},
    {"--capture", 1},         {"--capture-sequence", 1}, {"--capture-albedo", 1},
    {"--frames", 1},          {"--dump-weather-map", 1},
    {"--reference", 1},       {"--reference-mode", 1}, {"--debug-view", 1},
    {"--report-at", 1},       {"--game-time", 1},     {"--freeze-time", 0},
    {"--debug-filter", 2},    {"--editor", 0},        {"--editor-command", 1},
    {"--set-at", 2}};

std::string quoted(const std::string &text) {
  if (text.find_first_of(" \t'\"\\$`*?") == std::string::npos && !text.empty()) {
    return text;
  }
  std::string out = "'";
  for (char c : text) {
    out += c == '\'' ? std::string("'\\''") : std::string(1, c);
  }
  return out + "'";
}

std::string jsonString(const std::string &text) {
  std::string out = "\"";
  for (char c : text) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (static_cast<unsigned char>(c) < 0x20) {
      char escaped[8];
      std::snprintf(escaped, sizeof(escaped), "\\u%04x", c);
      out += escaped;
    } else {
      out += c;
    }
  }
  return out + "\"";
}

std::string number(double value) {
  if (!std::isfinite(value)) {
    return "null";
  }
  char text[32];
  std::snprintf(text, sizeof(text), "%.9g", value);
  return text;
}

std::string triple(const float (&v)[3]) {
  return "[" + number(v[0]) + ", " + number(v[1]) + ", " + number(v[2]) + "]";
}

std::filesystem::path reportsRoot() {
  const char *home = std::getenv("HOME");
  return std::filesystem::path(home ? home : ".") / "meridian-reports";
}

} // namespace

Report::Report(std::span<const std::string> words, std::span<const ViewOption> gameViewOptions)
    : executable_(std::filesystem::read_symlink("/proc/self/exe")) {
  // The kept options that a --capture-views line may set too go on the view
  // line; the look's are written anew by Game::writeLook.
  std::map<std::string_view, int> dropped = kDroppedOptions;
  std::map<std::string_view, int> onViewLine = {{"--time-scale", 1}};
  for (const ViewOption &option : gameViewOptions) {
    (option.fromLook ? dropped : onViewLine)[option.name] = option.values;
  }
  for (size_t i = 0; i < words.size(); ++i) {
    if (const auto drop = dropped.find(words[i]); drop != dropped.end()) {
      i += size_t(drop->second);
      continue;
    }
    if (const auto view = onViewLine.find(words[i]); view != onViewLine.end()) {
      for (size_t k = 0; k <= size_t(view->second) && i + k < words.size(); ++k) {
        viewArgs_.push_back(words[i + k]);
      }
      i += size_t(view->second);
      continue;
    }
    keptArgs_.push_back(words[i]);
  }
}

void Report::begin(Renderer &renderer) {
  const std::time_t now = std::time(nullptr);
  char stamp[32];
  std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", std::localtime(&now));
  directory_ = reportsRoot() / stamp;
  for (int n = 2; std::filesystem::exists(directory_); ++n) {
    directory_ = reportsRoot() / (std::string(stamp) + "_" + std::to_string(n));
  }
  std::filesystem::create_directories(directory_ / "views");
  restoreView_ = renderer.debugView();
  renderer.setDebugView(DebugView::None);
  renderer.keepDebugTargets(true);
  renderer.requestCapture(directory_ / "shot.png");
}

void Report::finish(Renderer &renderer, const Game &game, const ReportState &state) {
  const uint32_t x = renderer.renderWidth() / 2;
  const uint32_t y = renderer.renderHeight() / 2;
  const std::optional<PixelPick> pick = renderer.pick(x, y);
  for (uint32_t v = 1; v < uint32_t(DebugView::Count); ++v) {
    const auto view = DebugView(v);
    renderer.saveDebugView(view, directory_ / "views" /
                                     (std::string(debugViewName(view)) + ".png"));
  }
  renderer.keepDebugTargets(false);
  renderer.setDebugView(restoreView_);

  std::ofstream json(directory_ / "pixel.json");
  json << "{\n";
  json << "  \"render_pixel\": [" << x << ", " << y << "],\n";
  if (pick) {
    auto optional = [](const std::optional<uint32_t> &value) {
      return value ? std::to_string(*value) : std::string("null");
    };
    json << "  \"kind\": " << jsonString(pickKindName(pick->kind)) << ",\n";
    json << "  \"instance\": " << pick->instance << ",\n";
    json << "  \"placed\": " << (pick->placed ? "true" : "false") << ",\n";
    json << "  \"mesh\": " << optional(pick->mesh) << ",\n";
    json << "  \"mesh_name\": " << jsonString(pick->meshName) << ",\n";
    json << "  \"material\": " << optional(pick->material) << ",\n";
    json << "  \"material_name\": " << jsonString(pick->materialName) << ",\n";
    json << "  \"cluster\": " << optional(pick->cluster) << ",\n";
    json << "  \"lod_level\": " << optional(pick->lodLevel) << ",\n";
    json << "  \"far_cell\": " << optional(pick->farCell) << ",\n";
    json << "  \"distance_m\": " << number(pick->distance) << ",\n";
    json << "  \"views\": {\n";
    json << "    \"base-color\": [" << number(pick->baseColor[0]) << ", "
         << number(pick->baseColor[1]) << ", " << number(pick->baseColor[2]) << "],\n";
    json << "    \"lod\": {\"kind\": " << jsonString(pickKindName(pick->kind))
         << ", \"level\": " << optional(pick->lodLevel) << "},\n";
    if (pick->lit) {
      json << "    \"stretch\": {\"texels_per_m\": " << number(pick->texelsPerMeter)
           << ", \"ratio\": " << number(pick->stretch) << "},\n";
      json << "    \"light_cd_m2\": {\"sun_diffuse\": " << triple(pick->sunDiffuse)
           << ", \"sun_specular\": " << triple(pick->sunSpecular)
           << ", \"ambient_diffuse\": " << triple(pick->ambientDiffuse)
           << ", \"ambient_specular\": " << triple(pick->ambientSpecular) << "},\n";
    } else {
      json << "    \"stretch\": null,\n    \"light_cd_m2\": null,\n";
    }
    json << "    \"luminance\": {\"hdr_cd_m2\": " << triple(pick->hdr)
         << ", \"ev_from_grey\": " << number(pick->ev)
         << ", \"exposure\": " << number(pick->exposure) << "}\n";
    json << "  },\n";
    const char *modes[] = {"none", "solo", "hide"};
    json << "  \"filter\": {\"mode\": \"" << modes[uint32_t(state.filter.mode)]
         << "\", \"target\": \"" << (state.filter.material ? "material" : "instance")
         << "\", \"id\": " << state.filter.target << "},\n";
    json << "  \"time_frozen\": " << (state.timeFrozen ? "true" : "false") << "\n";
  } else {
    json << "  \"error\": \"no debug targets\"\n";
  }
  json << "}\n";

  std::ofstream(directory_ / "legend.txt")
      << lodViewLegend() << "\n" << luminanceViewLegend();

  // A --capture run steps game time by 1/60 s per frame; start it so its
  // last frame lands on this one's game time.
  const double reproSeconds = state.reproFrames / 60.0 * state.timeScale;
  const Camera &c = state.camera;
  std::string view;
  for (const std::string &arg : viewArgs_) {
    view += " " + quoted(arg);
  }
  view += " --camera " + number(c.position.x) + " " + number(c.position.y) + " " +
          number(c.position.z) + " " + number(c.yaw) + " " + number(c.pitch);
  for (const std::string &arg : game.writeLook(directory_)) {
    view += " " + quoted(arg);
  }
  if (state.timeFrozen) {
    view += " --freeze-time --game-time " + number(state.gameSeconds);
  } else if (std::abs(state.gameSeconds - reproSeconds) > 1e-6) {
    view += " --game-time " + number(state.gameSeconds - reproSeconds);
  }
  view += " --frames " + std::to_string(state.reproFrames);
  std::string line = "flock /tmp/meridian-gpu.lock " + quoted(executable_.string());
  for (const std::string &arg : keptArgs_) {
    line += " " + quoted(arg);
  }
  for (const std::string &arg : state.liveSettings) {
    line += " " + quoted(arg);
  }
  // The second line is the same shot as a --capture-views line (which skips
  // the first), so bundles concatenate into a view list.
  std::ofstream(directory_ / "repro.txt")
      << line << view << " --capture " << quoted((directory_ / "repro.png").string()) << "\n"
      << directory_.filename().string() << view << "\n";

  std::printf("Report: %s\n", directory_.c_str());
  std::fflush(stdout);
  directory_.clear();
}

} // namespace meridian::app
