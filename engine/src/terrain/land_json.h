#pragma once

// Reads the made land's descriptions: recipes, stands, covers.

#include <glaze/glaze.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace meridian {

template <typename T> inline T readJson(const std::filesystem::path &path) {
  std::ifstream stream(path);
  if (!stream) {
    throw std::runtime_error("cannot open " + path.string());
  }
  std::stringstream text;
  text << stream.rdbuf();
  T value{};
  const std::string content = text.str();
  if (const auto error = glz::read_json(value, content)) {
    throw std::runtime_error(path.string() + ": " + glz::format_error(error, content));
  }
  return value;
}

// All of a description as text, for the key of what is made from it: a field added later is in it too.
template <typename T> inline std::string asJson(const T &value) {
  std::string text;
  if (glz::write_json(value, text)) {
    throw std::runtime_error("can't write a description as text");
  }
  return text;
}

} // namespace meridian
