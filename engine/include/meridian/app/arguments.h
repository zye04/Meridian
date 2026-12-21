#pragma once

// Walks a command line flag by flag. A parser looks at flag(), takes the
// values it needs, and leaves the walk on its last value; next() then steps
// to the following flag. Every reader throws std::runtime_error naming the
// flag when a value is missing or not one it takes.

#include <initializer_list>
#include <span>
#include <string>
#include <string_view>

namespace meridian::app {

class Arguments {
public:
  explicit Arguments(std::span<const std::string> words) : words_(words) {}

  bool done() const { return position_ >= words_.size(); }
  void next() { flag_ = ++position_; }
  const std::string &flag() const { return words_[flag_]; }

  std::string text();
  float number();
  int integer();
  // "on" or "off".
  bool onOff();
  // The index of the value among `names`.
  size_t choice(std::initializer_list<std::string_view> names);
  // The word after the last one taken, or nothing at the end.
  std::string_view peek() const {
    return position_ + 1 < words_.size() ? std::string_view(words_[position_ + 1])
                                         : std::string_view{};
  }

private:
  std::span<const std::string> words_;
  size_t position_ = 0;
  size_t flag_ = 0;
};

} // namespace meridian::app
