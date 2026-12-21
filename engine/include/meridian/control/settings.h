#pragma once

// The settings registry: every tunable value declared once, with its type,
// range, phase and doc, so the command line, preset files, the inspector
// panel and agents all reach the same values through one table
// (docs/history/designs/2026-12-21-settings-and-commands-design.md).
//
// A setting is a field of a plain struct (an "owner", e.g. RendererSettings).
// The registry stores type-erased get/set functions into that field; the app
// binds one instance of each owner struct, and the layer stack writes the
// resolved values into it.

#include <meridian/math/vec3.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <variant>
#include <vector>

namespace meridian::control {

// When a change takes effect.
enum class Phase {
  Live,    // the next frame, no stall
  Rebuild, // waits for the GPU, recreates targets or pipelines, resets history
  Load,    // only when the scene is built: needs a restart
};
const char *phaseName(Phase phase);

enum class Type { Bool, Int, Float, Enum, String, Vec3 };
const char *typeName(Type type);

// Enums are held as their integer value.
using Value = std::variant<bool, int, float, std::string, Vec3>;

struct Range {
  float min = 0.0f;
  float max = 0.0f;
};

struct EnumName {
  std::string_view name;
  int value = 0;
};

// What an entry declares besides its field.
struct Spec {
  std::string_view key; // <domain>.<name>, e.g. "shadows.cascade-blend"
  std::string_view doc;
  Phase phase = Phase::Live;
  // Why the setting is not Live (required when phase != Live).
  std::string_view why = {};
  std::optional<Range> range = std::nullopt; // numbers: values outside are refused
  std::span<const EnumName> names = {};      // enums: every value's name
  // Old spellings kept during the migration: a game flag taking one value
  // ("--cascade-blend") and/or an --effects key ("cloud-base-light").
  std::string_view legacyFlag = {};
  std::string_view legacyEffect = {};
};

struct Setting {
  Spec spec;
  Type type = Type::Bool;
  std::type_index owner = typeid(void);
  Value defaultValue;
  std::function<Value(const void *owner)> get;
  std::function<void(void *owner, const Value &value)> set;
  // The field's address in an owner instance (the drift test compares it
  // with the struct's reflected members).
  std::function<const void *(const void *owner)> address;
};

class Registry {
public:
  // Throws on a duplicate key, an empty doc, a missing `why` for a non-Live
  // setting, a missing enum name list, or a default outside the range.
  void add(Setting setting);

  const Setting *find(std::string_view key) const;
  const Setting *findLegacyFlag(std::string_view flag) const;
  const Setting *findLegacyEffect(std::string_view name) const;
  // Every setting, sorted by key.
  std::vector<const Setting *> sorted() const;
  const std::vector<Setting> &all() const { return settings_; }

  // The instance of an owner struct that get/set act on. It must outlive
  // the registry's use.
  template <class Owner> void bind(Owner &owner) { owners_[typeid(Owner)] = &owner; }
  void *boundOwner(std::type_index owner) const;

  Value get(const Setting &setting) const;
  // Checks the value (validate) and writes it into the bound owner.
  void set(const Setting &setting, const Value &value) const;

  // Throws std::invalid_argument with a message naming the key when the
  // value has the wrong type, is outside the range, is not finite or is not
  // one of the enum's values.
  void validate(const Setting &setting, const Value &value) const;
  // Text forms, as the command line and the console take them: bools
  // on/off/true/false/1/0, numbers, enum names, vec3 "x,y,z".
  Value parse(const Setting &setting, std::string_view text) const;
  std::string format(const Setting &setting, const Value &value) const;

private:
  std::vector<Setting> settings_;
  std::unordered_map<std::string, size_t> byKey_;
  std::unordered_map<std::type_index, void *> owners_;
};

// ---- Declaring entries ------------------------------------------------------

namespace detail {

template <class T> constexpr Type typeOf() {
  if constexpr (std::is_same_v<T, bool>) {
    return Type::Bool;
  } else if constexpr (std::is_enum_v<T>) {
    return Type::Enum;
  } else if constexpr (std::is_same_v<T, int> || std::is_same_v<T, std::uint32_t>) {
    return Type::Int;
  } else if constexpr (std::is_same_v<T, float>) {
    return Type::Float;
  } else if constexpr (std::is_same_v<T, std::string>) {
    return Type::String;
  } else if constexpr (std::is_same_v<T, Vec3>) {
    return Type::Vec3;
  } else {
    static_assert(!sizeof(T), "unsupported setting type");
  }
}

template <class T> Value toValue(const T &v) {
  if constexpr (std::is_enum_v<T> || std::is_same_v<T, std::uint32_t>) {
    return static_cast<int>(v);
  } else {
    return v;
  }
}

template <class T> T fromValue(const Value &v) {
  if constexpr (std::is_enum_v<T> || std::is_same_v<T, std::uint32_t>) {
    return static_cast<T>(std::get<int>(v));
  } else {
    return std::get<T>(v);
  }
}

template <class Owner, class T, class Access>
Setting makeSetting(const Spec &spec, Access access) {
  Setting s;
  s.spec = spec;
  s.type = typeOf<T>();
  s.owner = typeid(Owner);
  const Owner defaults{};
  s.defaultValue = toValue<T>(access(defaults));
  s.get = [access](const void *o) { return toValue<T>(access(*static_cast<const Owner *>(o))); };
  s.set = [access](void *o, const Value &v) {
    const_cast<T &>(access(*static_cast<const Owner *>(o))) = fromValue<T>(v);
  };
  s.address = [access](const void *o) -> const void * {
    return &access(*static_cast<const Owner *>(o));
  };
  return s;
}

} // namespace detail

// A field of the owner struct.
template <class Owner, class T> void add(Registry &registry, const Spec &spec, T Owner::*field) {
  registry.add(detail::makeSetting<Owner, T>(
      spec, [field](const Owner &o) -> const T & { return o.*field; }));
}

// A field of a struct inside the owner (e.g. RendererSettings::effects).
template <class Owner, class Group, class T>
void add(Registry &registry, const Spec &spec, Group Owner::*group, T Group::*field) {
  registry.add(detail::makeSetting<Owner, T>(
      spec, [group, field](const Owner &o) -> const T & { return (o.*group).*field; }));
}

// ---- Layers -----------------------------------------------------------------

// Where a value comes from, lowest first; the last layer that holds a key
// wins (the design's "Defaults and layers").
enum class Layer { Default, Baseline, User, Preset, CommandLine, Live, Count };
const char *layerName(Layer layer);

struct Entry {
  Value value;
  std::string origin; // e.g. "presets/baseline.json", "--cascade-blend", "inspector"
};

class Stack {
public:
  explicit Stack(Registry &registry) : registry_(registry) {}

  Registry &registry() const { return registry_; }

  // Validates the key and value (throws std::invalid_argument).
  void put(Layer layer, std::string_view key, const Value &value, std::string origin);
  void putText(Layer layer, std::string_view key, std::string_view text, std::string origin);
  void erase(Layer layer, std::string_view key);
  void clear(Layer layer);
  const std::map<std::string, Entry> &entries(Layer layer) const;

  // Writes every setting into its bound owner: the default, then each layer
  // in order. Fields that are not registered are left as they are.
  void resolve();
  // After resolve: the layer and origin each key's value came from.
  Layer source(std::string_view key) const;
  const std::string &origin(std::string_view key) const;
  // The value the layers below `layer` give (what a reset of `layer` shows).
  Value valueBelow(const Setting &setting, Layer layer) const;

  // Load-phase changes asked for while running: held here, applied by a
  // restart (they never reach the owner structs).
  void stage(std::string_view key, const Value &value);
  void unstage(std::string_view key);
  const std::map<std::string, Value> &staged() const { return staged_; }

private:
  Registry &registry_;
  std::array<std::map<std::string, Entry>, static_cast<size_t>(Layer::Count)> layers_;
  std::unordered_map<std::string, std::pair<Layer, std::string>> sources_;
  std::map<std::string, Value> staged_;
};

} // namespace meridian::control
