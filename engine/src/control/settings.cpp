#include <meridian/control/settings.h>

#include <algorithm>
#include <charconv>
#include <cstdio>

namespace meridian::control {

const char *phaseName(Phase phase) {
  switch (phase) {
  case Phase::Live:
    return "live";
  case Phase::Rebuild:
    return "rebuild";
  case Phase::Load:
    return "load";
  }
  return "?";
}

const char *typeName(Type type) {
  switch (type) {
  case Type::Bool:
    return "bool";
  case Type::Int:
    return "int";
  case Type::Float:
    return "float";
  case Type::Enum:
    return "enum";
  case Type::String:
    return "string";
  case Type::Vec3:
    return "vec3";
  }
  return "?";
}

const char *layerName(Layer layer) {
  switch (layer) {
  case Layer::Default:
    return "default";
  case Layer::Baseline:
    return "baseline";
  case Layer::User:
    return "user";
  case Layer::Preset:
    return "preset";
  case Layer::CommandLine:
    return "command line";
  case Layer::Live:
    return "live";
  case Layer::Count:
    break;
  }
  return "?";
}

namespace {

std::invalid_argument error(const Setting &s, const std::string &what) {
  return std::invalid_argument(std::string(s.spec.key) + ": " + what);
}

std::string trimmed(std::string_view text) {
  const size_t begin = text.find_first_not_of(" \t");
  if (begin == std::string_view::npos) {
    return {};
  }
  const size_t end = text.find_last_not_of(" \t");
  return std::string(text.substr(begin, end - begin + 1));
}

std::optional<float> parseFloat(std::string_view text) {
  const std::string t = trimmed(text);
  float value = 0.0f;
  const auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), value);
  if (ec != std::errc() || end != t.data() + t.size() || t.empty()) {
    return std::nullopt;
  }
  return value;
}

// The shortest text that reads back as the same float.
std::string floatText(float value) {
  char buffer[32];
  const auto [end, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value);
  return ec == std::errc() ? std::string(buffer, end) : std::to_string(value);
}

} // namespace

void Registry::add(Setting setting) {
  const Spec &spec = setting.spec;
  const std::string key(spec.key);
  if (key.empty() || key.find('.') == std::string::npos) {
    throw std::logic_error("setting key '" + key + "' is not <domain>.<name>");
  }
  if (byKey_.contains(key)) {
    throw std::logic_error("setting " + key + " is registered twice");
  }
  if (spec.doc.empty()) {
    throw std::logic_error("setting " + key + " has no doc");
  }
  if (spec.phase != Phase::Live && spec.why.empty()) {
    throw std::logic_error("setting " + key + " is not live and does not say why");
  }
  if (setting.type == Type::Enum && spec.names.empty()) {
    throw std::logic_error("enum setting " + key + " lists no names");
  }
  for (const Setting &other : settings_) {
    if (!spec.legacyFlag.empty() && other.spec.legacyFlag == spec.legacyFlag) {
      throw std::logic_error("legacy flag " + std::string(spec.legacyFlag) + " is registered twice");
    }
    if (!spec.legacyEffect.empty() && other.spec.legacyEffect == spec.legacyEffect) {
      throw std::logic_error("legacy effect " + std::string(spec.legacyEffect) +
                             " is registered twice");
    }
  }
  validate(setting, setting.defaultValue); // a default outside its own range is a bug
  byKey_[key] = settings_.size();
  settings_.push_back(std::move(setting));
}

const Setting *Registry::find(std::string_view key) const {
  const auto it = byKey_.find(std::string(key));
  return it == byKey_.end() ? nullptr : &settings_[it->second];
}

const Setting *Registry::findLegacyFlag(std::string_view flag) const {
  for (const Setting &s : settings_) {
    if (!s.spec.legacyFlag.empty() && s.spec.legacyFlag == flag) {
      return &s;
    }
  }
  return nullptr;
}

const Setting *Registry::findLegacyEffect(std::string_view name) const {
  for (const Setting &s : settings_) {
    if (!s.spec.legacyEffect.empty() && s.spec.legacyEffect == name) {
      return &s;
    }
  }
  return nullptr;
}

std::vector<const Setting *> Registry::sorted() const {
  std::vector<const Setting *> out;
  out.reserve(settings_.size());
  for (const Setting &s : settings_) {
    out.push_back(&s);
  }
  std::sort(out.begin(), out.end(),
            [](const Setting *a, const Setting *b) { return a->spec.key < b->spec.key; });
  return out;
}

void *Registry::boundOwner(std::type_index owner) const {
  const auto it = owners_.find(owner);
  if (it == owners_.end()) {
    throw std::logic_error(std::string("no settings struct bound for ") + owner.name());
  }
  return it->second;
}

Value Registry::get(const Setting &setting) const { return setting.get(boundOwner(setting.owner)); }

void Registry::set(const Setting &setting, const Value &value) const {
  validate(setting, value);
  setting.set(boundOwner(setting.owner), value);
}

void Registry::validate(const Setting &s, const Value &value) const {
  switch (s.type) {
  case Type::Bool:
    if (!std::holds_alternative<bool>(value)) {
      throw error(s, "takes on or off");
    }
    return;
  case Type::Int:
  case Type::Enum: {
    if (!std::holds_alternative<int>(value)) {
      throw error(s, s.type == Type::Enum ? "takes a name" : "takes an integer");
    }
    const int v = std::get<int>(value);
    if (s.type == Type::Enum) {
      const bool known = std::any_of(s.spec.names.begin(), s.spec.names.end(),
                                     [v](const EnumName &n) { return n.value == v; });
      if (!known) {
        throw error(s, "no value " + std::to_string(v));
      }
    } else if (s.spec.range && (v < s.spec.range->min || v > s.spec.range->max)) {
      throw error(s, "takes " + floatText(s.spec.range->min) + ".." +
                         floatText(s.spec.range->max) + " (got " + std::to_string(v) + ")");
    }
    return;
  }
  case Type::Float: {
    if (!std::holds_alternative<float>(value)) {
      throw error(s, "takes a number");
    }
    const float v = std::get<float>(value);
    if (!std::isfinite(v)) {
      throw error(s, "needs a finite value");
    }
    if (s.spec.range && (v < s.spec.range->min || v > s.spec.range->max)) {
      throw error(s, "takes " + floatText(s.spec.range->min) + ".." +
                         floatText(s.spec.range->max) + " (got " + floatText(v) + ")");
    }
    return;
  }
  case Type::String:
    if (!std::holds_alternative<std::string>(value)) {
      throw error(s, "takes text");
    }
    return;
  case Type::Vec3: {
    if (!std::holds_alternative<Vec3>(value)) {
      throw error(s, "takes x,y,z");
    }
    const Vec3 v = std::get<Vec3>(value);
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
      throw error(s, "needs finite values");
    }
    return;
  }
  }
}

Value Registry::parse(const Setting &s, std::string_view text) const {
  const std::string t = trimmed(text);
  Value value;
  switch (s.type) {
  case Type::Bool:
    if (t == "on" || t == "true" || t == "1") {
      value = true;
    } else if (t == "off" || t == "false" || t == "0") {
      value = false;
    } else {
      throw error(s, "takes on or off (got '" + t + "')");
    }
    break;
  case Type::Int: {
    int v = 0;
    const auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), v);
    if (ec != std::errc() || end != t.data() + t.size() || t.empty()) {
      throw error(s, "takes an integer (got '" + t + "')");
    }
    value = v;
    break;
  }
  case Type::Enum: {
    const auto it = std::find_if(s.spec.names.begin(), s.spec.names.end(),
                                 [&](const EnumName &n) { return n.name == t; });
    if (it == s.spec.names.end()) {
      std::string names;
      for (const EnumName &n : s.spec.names) {
        names += (names.empty() ? "" : ", ") + std::string(n.name);
      }
      throw error(s, "takes " + names + " (got '" + t + "')");
    }
    value = it->value;
    break;
  }
  case Type::Float: {
    const std::optional<float> v = parseFloat(t);
    if (!v) {
      throw error(s, "takes a number (got '" + t + "')");
    }
    value = *v;
    break;
  }
  case Type::String:
    value = t;
    break;
  case Type::Vec3: {
    float parts[3];
    size_t begin = 0;
    for (int i = 0; i < 3; ++i) {
      const size_t end = i < 2 ? t.find(',', begin) : t.size();
      const std::optional<float> v =
          end == std::string::npos ? std::nullopt : parseFloat(std::string_view(t).substr(begin, end - begin));
      if (!v) {
        throw error(s, "takes x,y,z (got '" + t + "')");
      }
      parts[i] = *v;
      begin = end + 1;
    }
    value = Vec3{parts[0], parts[1], parts[2]};
    break;
  }
  }
  validate(s, value);
  return value;
}

std::string Registry::format(const Setting &s, const Value &value) const {
  switch (s.type) {
  case Type::Bool:
    return std::get<bool>(value) ? "on" : "off";
  case Type::Int:
    return std::to_string(std::get<int>(value));
  case Type::Enum:
    for (const EnumName &n : s.spec.names) {
      if (n.value == std::get<int>(value)) {
        return std::string(n.name);
      }
    }
    return std::to_string(std::get<int>(value));
  case Type::Float:
    return floatText(std::get<float>(value));
  case Type::String:
    return std::get<std::string>(value);
  case Type::Vec3: {
    const Vec3 v = std::get<Vec3>(value);
    return floatText(v.x) + "," + floatText(v.y) + "," + floatText(v.z);
  }
  }
  return {};
}

// ---- Stack -------------------------------------------------------------------

namespace {
size_t index(Layer layer) { return static_cast<size_t>(layer); }
} // namespace

void Stack::put(Layer layer, std::string_view key, const Value &value, std::string origin) {
  if (layer == Layer::Default || layer == Layer::Count) {
    throw std::logic_error("the default layer is the code's");
  }
  const Setting *s = registry_.find(key);
  if (!s) {
    throw std::invalid_argument("unknown setting " + std::string(key) +
                                " (--list-settings lists them)");
  }
  registry_.validate(*s, value);
  layers_[index(layer)][std::string(key)] = {value, std::move(origin)};
}

void Stack::putText(Layer layer, std::string_view key, std::string_view text, std::string origin) {
  const Setting *s = registry_.find(key);
  if (!s) {
    throw std::invalid_argument("unknown setting " + std::string(key) +
                                " (--list-settings lists them)");
  }
  put(layer, key, registry_.parse(*s, text), std::move(origin));
}

void Stack::erase(Layer layer, std::string_view key) { layers_[index(layer)].erase(std::string(key)); }

void Stack::clear(Layer layer) { layers_[index(layer)].clear(); }

const std::map<std::string, Entry> &Stack::entries(Layer layer) const {
  return layers_[index(layer)];
}

void Stack::resolve() {
  sources_.clear();
  for (const Setting &s : registry_.all()) {
    const std::string key(s.spec.key);
    const Value *value = &s.defaultValue;
    Layer from = Layer::Default;
    const std::string *origin = nullptr;
    for (size_t l = index(Layer::Baseline); l < index(Layer::Count); ++l) {
      const auto it = layers_[l].find(key);
      if (it != layers_[l].end()) {
        value = &it->second.value;
        from = static_cast<Layer>(l);
        origin = &it->second.origin;
      }
    }
    registry_.set(s, *value);
    sources_[key] = {from, origin ? *origin : std::string("code")};
  }
}

Layer Stack::source(std::string_view key) const {
  const auto it = sources_.find(std::string(key));
  return it == sources_.end() ? Layer::Default : it->second.first;
}

const std::string &Stack::origin(std::string_view key) const {
  static const std::string code = "code";
  const auto it = sources_.find(std::string(key));
  return it == sources_.end() ? code : it->second.second;
}

Value Stack::valueBelow(const Setting &setting, Layer layer) const {
  const std::string key(setting.spec.key);
  Value value = setting.defaultValue;
  for (size_t l = index(Layer::Baseline); l < index(layer); ++l) {
    const auto it = layers_[l].find(key);
    if (it != layers_[l].end()) {
      value = it->second.value;
    }
  }
  return value;
}

void Stack::stage(std::string_view key, const Value &value) {
  const Setting *s = registry_.find(key);
  if (!s) {
    throw std::invalid_argument("unknown setting " + std::string(key));
  }
  registry_.validate(*s, value);
  staged_[std::string(key)] = value;
}

void Stack::unstage(std::string_view key) { staged_.erase(std::string(key)); }

} // namespace meridian::control
