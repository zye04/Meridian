#include <meridian/control/json_io.h>

#include <glaze/glaze.hpp>

#include <charconv>
#include <cmath>
#include <fstream>
#include <optional>
#include <sstream>
#include <vector>

namespace meridian::control {

// Named (not anonymous) namespace: clang refuses glaze's reflection of types
// without linkage.
namespace json_detail {

struct PresetFile {
  std::map<std::string, glz::generic> settings;
};

// One row of --list-settings --json: written by glaze's reflection.
struct SettingInfo {
  std::string key;
  std::string type;
  std::string phase;
  std::string why;
  std::optional<std::array<double, 2>> range;
  std::vector<std::string> names;
  glz::generic engineDefault;
  glz::generic value;
  std::string source;
  std::string origin;
  std::string legacyFlag;
  std::string legacyEffect;
  std::string doc;
};

} // namespace json_detail

using json_detail::PresetFile;
using json_detail::SettingInfo;

namespace {

// A float as the double with the same shortest text (0.15f writes as 0.15,
// not 0.15000000596).
double shortest(float value) {
  char buffer[32];
  const auto [end, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value);
  double out = value;
  if (ec == std::errc()) {
    std::from_chars(buffer, end, out);
  }
  return out;
}

glz::generic toJson(const Registry &registry, const Setting &s, const Value &value) {
  switch (s.type) {
  case Type::Bool:
    return glz::generic(std::get<bool>(value));
  case Type::Int:
    return glz::generic(static_cast<double>(std::get<int>(value)));
  case Type::Float:
    return glz::generic(shortest(std::get<float>(value)));
  case Type::Enum:
    return glz::generic(registry.format(s, value));
  case Type::String:
    return glz::generic(std::get<std::string>(value));
  case Type::Vec3: {
    const Vec3 v = std::get<Vec3>(value);
    return glz::generic::array_t{glz::generic(shortest(v.x)), glz::generic(shortest(v.y)),
                                 glz::generic(shortest(v.z))};
  }
  }
  return {};
}

Value fromJson(const Registry &registry, const Setting &s, const glz::generic &json) {
  const auto wrong = [&](const char *expected) {
    return std::invalid_argument(std::string(s.spec.key) + ": takes " + expected);
  };
  Value value;
  switch (s.type) {
  case Type::Bool:
    if (!json.is_boolean()) {
      throw wrong("true or false");
    }
    value = json.get<bool>();
    break;
  case Type::Int: {
    if (!json.is_number()) {
      throw wrong("an integer");
    }
    const double d = json.get<double>();
    // Range first: casting a double outside int's range is undefined.
    if (!(d >= -2147483648.0 && d <= 2147483647.0) || d != std::trunc(d)) {
      throw wrong("an integer");
    }
    value = static_cast<int>(d);
    break;
  }
  case Type::Float:
    if (!json.is_number()) {
      throw wrong("a number");
    }
    value = static_cast<float>(json.get<double>());
    break;
  case Type::Enum:
    if (!json.is_string()) {
      throw wrong("a name");
    }
    return registry.parse(s, json.get<std::string>());
  case Type::String:
    if (!json.is_string()) {
      throw wrong("text");
    }
    value = json.get<std::string>();
    break;
  case Type::Vec3: {
    if (!json.is_array() || json.size() != 3) {
      throw wrong("[x, y, z]");
    }
    const auto &a = json.get_array();
    for (const auto &part : a) {
      if (!part.is_number()) {
        throw wrong("[x, y, z]");
      }
    }
    value = Vec3{static_cast<float>(a[0].get<double>()), static_cast<float>(a[1].get<double>()),
                 static_cast<float>(a[2].get<double>())};
    break;
  }
  }
  registry.validate(s, value);
  return value;
}

std::string readFile(const std::filesystem::path &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("can't read settings file " + path.string());
  }
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}

} // namespace

void readPreset(Stack &stack, Layer layer, const std::filesystem::path &path) {
  const std::string text = readFile(path);
  PresetFile preset;
  if (const auto ec = glz::read_json(preset, text)) {
    throw std::runtime_error(path.string() + ": " + glz::format_error(ec, text));
  }
  const Registry &registry = stack.registry();
  for (const auto &[key, json] : preset.settings) {
    const Setting *s = registry.find(key);
    if (!s) {
      throw std::runtime_error(path.string() + ": unknown setting " + key +
                               " (--list-settings lists them)");
    }
    try {
      stack.put(layer, key, fromJson(registry, *s, json), path.string());
    } catch (const std::invalid_argument &e) {
      throw std::runtime_error(path.string() + ": " + e.what());
    }
  }
}

std::string presetJson(const Registry &registry, const std::map<std::string, Value> &values) {
  PresetFile preset;
  for (const auto &[key, value] : values) {
    const Setting *s = registry.find(key);
    if (!s) {
      throw std::invalid_argument("unknown setting " + key);
    }
    preset.settings[key] = toJson(registry, *s, value);
  }
  std::string out;
  if (const auto ec = glz::write<glz::opts{.prettify = true}>(preset, out)) {
    throw std::runtime_error("can't write a preset: " + glz::format_error(ec, out));
  }
  return out + "\n";
}

void writePreset(const Registry &registry, const std::map<std::string, Value> &values,
                 const std::filesystem::path &path) {
  const std::string text = presetJson(registry, values);
  std::ofstream file(path, std::ios::binary);
  if (!file || !(file << text)) {
    throw std::runtime_error("can't write settings file " + path.string());
  }
}

std::string listJson(const Stack &stack) {
  const Registry &registry = stack.registry();
  std::vector<SettingInfo> rows;
  for (const Setting *s : registry.sorted()) {
    SettingInfo row;
    row.key = s->spec.key;
    row.type = typeName(s->type);
    row.phase = phaseName(s->spec.phase);
    row.why = s->spec.why;
    if (s->spec.range) {
      row.range = std::array{shortest(s->spec.range->min), shortest(s->spec.range->max)};
    }
    for (const EnumName &n : s->spec.names) {
      row.names.emplace_back(n.name);
    }
    row.engineDefault = toJson(registry, *s, s->defaultValue);
    row.value = toJson(registry, *s, registry.get(*s));
    row.source = layerName(stack.source(s->spec.key));
    row.origin = stack.origin(s->spec.key);
    row.legacyFlag = s->spec.legacyFlag;
    row.legacyEffect = s->spec.legacyEffect;
    row.doc = s->spec.doc;
    rows.push_back(std::move(row));
  }
  std::string out;
  if (const auto ec = glz::write<glz::opts{.prettify = true}>(rows, out)) {
    throw std::runtime_error("can't write the settings list: " + glz::format_error(ec, out));
  }
  return out + "\n";
}

namespace {

std::string allowed(const Registry &registry, const Setting &s) {
  if (s.type == Type::Enum) {
    std::string names;
    for (const EnumName &n : s.spec.names) {
      names += (names.empty() ? "" : ", ") + std::string(n.name);
    }
    return names;
  }
  if (s.type == Type::Bool) {
    return "on, off";
  }
  if (s.spec.range) {
    return registry.format(s, s.type == Type::Int ? Value(static_cast<int>(s.spec.range->min))
                                                  : Value(s.spec.range->min)) +
           " .. " +
           registry.format(s, s.type == Type::Int ? Value(static_cast<int>(s.spec.range->max))
                                                  : Value(s.spec.range->max));
  }
  return typeName(s.type);
}

std::string legacy(const Setting &s) {
  std::string out;
  if (!s.spec.legacyFlag.empty()) {
    out += std::string(s.spec.legacyFlag);
  }
  if (!s.spec.legacyEffect.empty()) {
    out += (out.empty() ? "" : ", ") + std::string("--effects ") + std::string(s.spec.legacyEffect);
  }
  return out;
}

} // namespace

std::string listMarkdown(const Stack &stack) {
  const Registry &registry = stack.registry();
  std::string out = "| Key | Values | Default | Phase | Old flag | What it does |\n"
                    "|---|---|---|---|---|---|\n";
  for (const Setting *s : registry.sorted()) {
    std::string phase = phaseName(s->spec.phase);
    if (s->spec.phase != Phase::Live) {
      phase += ": " + std::string(s->spec.why);
    }
    const std::string old = legacy(*s);
    out += "| `" + std::string(s->spec.key) + "` | " + allowed(registry, *s) + " | `" +
           registry.format(*s, s->defaultValue) + "` | " + phase + " | " +
           (old.empty() ? "" : "`" + old + "`") + " | " + std::string(s->spec.doc) + " |\n";
  }
  return out;
}

std::string listText(const Stack &stack) {
  const Registry &registry = stack.registry();
  std::string out;
  for (const Setting *s : registry.sorted()) {
    out += std::string(s->spec.key) + " = " + registry.format(*s, registry.get(*s)) + "  (" +
           layerName(stack.source(s->spec.key)) + ": " + stack.origin(s->spec.key) + ")\n";
    out += "    " + allowed(registry, *s) + "; default " + registry.format(*s, s->defaultValue) +
           "; " + phaseName(s->spec.phase);
    if (s->spec.phase != Phase::Live) {
      out += " (" + std::string(s->spec.why) + ")";
    }
    const std::string old = legacy(*s);
    if (!old.empty()) {
      out += "; old: " + old;
    }
    out += "\n    " + std::string(s->spec.doc) + "\n";
  }
  return out;
}

} // namespace meridian::control
