#pragma once

// The command layer: every action as a named command with text arguments
// and a text result, so the editor console, scripts and agents run the
// same things (docs/history/designs/2026-12-21-settings-and-commands-design.md,
// step 1). Commands run on the main thread, between frames.

#include <meridian/control/settings.h>

#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace meridian::control {

struct Result {
  bool ok = true;
  std::string message;
};

struct Command {
  std::string name;
  std::string usage; // "KEY=VALUE [KEY=VALUE ...]"
  std::string help;  // one line
  std::function<Result(std::span<const std::string> args)> run;
};

class Commands {
public:
  // Throws std::logic_error on a duplicate name.
  void add(Command command);
  // Splits a line on whitespace ("set a=1 b=2"); double quotes keep spaces
  // and '#' in a word ("capture \"my shot.png\""); '#' at the start of a
  // word starts a comment. An empty line is ok and does nothing.
  Result run(std::string_view line);
  const std::map<std::string, Command> &all() const { return commands_; }

private:
  std::map<std::string, Command> commands_;
};

// The words of a command line, as Commands::run splits it (throws
// std::invalid_argument on an unclosed quote).
std::vector<std::string> splitWords(std::string_view line);

// help, set, get, reset, list: the settings commands over a stack's Live
// layer. `changed` runs after a set or reset that changed a live or rebuild
// value (the app applies it before the next frame); load-phase sets are
// staged for a restart, as the inspector stages them.
void addSettingsCommands(Commands &commands, Stack &stack, std::function<void()> changed);

} // namespace meridian::control
