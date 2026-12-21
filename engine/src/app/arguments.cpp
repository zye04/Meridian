#include <meridian/app/arguments.h>

#include <stdexcept>

namespace meridian::app {

std::string Arguments::text() {
  if (position_ + 1 >= words_.size()) {
    throw std::runtime_error("missing value for " + flag());
  }
  return words_[++position_];
}

float Arguments::number() {
  const std::string value = text();
  try {
    return std::stof(value);
  } catch (const std::logic_error &) {
    throw std::runtime_error(flag() + " needs a number (got " + value + ")");
  }
}

int Arguments::integer() {
  const std::string value = text();
  try {
    return std::stoi(value);
  } catch (const std::logic_error &) {
    throw std::runtime_error(flag() + " needs a whole number (got " + value + ")");
  }
}

bool Arguments::onOff() { return choice({"off", "on"}) == 1; }

size_t Arguments::choice(std::initializer_list<std::string_view> names) {
  const std::string value = text();
  size_t index = 0;
  for (const std::string_view name : names) {
    if (value == name) {
      return index;
    }
    ++index;
  }
  std::string takes;
  index = 0;
  for (const std::string_view name : names) {
    takes += index == 0 ? "" : index + 1 == names.size() ? " or " : ", ";
    takes += name;
    ++index;
  }
  throw std::runtime_error(flag() + " takes " + takes + " (got " + value + ")");
}

} // namespace meridian::app
