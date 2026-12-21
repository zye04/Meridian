#pragma once

// Preset files and machine-readable listings for the settings registry.
// glaze (the JSON library) is included only by json_io.cpp, so it never
// reaches a public header.
//
// A preset file:
//   {
//     "settings": {
//       "lighting.sky-reflection": "filtered",
//       "shadows.cascade-blend": 0.3
//     }
//   }
// Bools are true/false, numbers are numbers, enums are their names, vec3 is
// [x, y, z]. Keys are written sorted, so saved files diff cleanly.

#include <meridian/control/settings.h>

#include <filesystem>
#include <map>
#include <string>

namespace meridian::control {

// Reads every key of the file into `layer` (origin: the path). Throws
// std::runtime_error naming the file and key on unknown keys, wrong types
// or out-of-range values.
void readPreset(Stack &stack, Layer layer, const std::filesystem::path &path);
// The preset text of `values` (key -> value; e.g. a layer's entries).
std::string presetJson(const Registry &registry, const std::map<std::string, Value> &values);
void writePreset(const Registry &registry, const std::map<std::string, Value> &values,
                 const std::filesystem::path &path);

// --list-settings: every setting with its type, phase, range, names, engine
// default, resolved value, source layer and origin, legacy spellings and doc.
std::string listJson(const Stack &stack);
std::string listMarkdown(const Stack &stack);
std::string listText(const Stack &stack);

} // namespace meridian::control
