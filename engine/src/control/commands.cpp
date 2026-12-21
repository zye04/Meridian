#include <meridian/control/commands.h>

#include <sstream>
#include <stdexcept>

namespace meridian::control {

void Commands::add(Command command) {
  if (commands_.contains(command.name)) {
    throw std::logic_error("command " + command.name + " is registered twice");
  }
  std::string name = command.name;
  commands_.emplace(std::move(name), std::move(command));
}

std::vector<std::string> splitWords(std::string_view line) {
  std::vector<std::string> words;
  std::string word;
  bool inWord = false, quoted = false;
  for (size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (quoted) {
      if (c == '"') {
        quoted = false;
      } else {
        word += c;
      }
    } else if (c == '"') {
      quoted = inWord = true;
    } else if (c == ' ' || c == '\t') {
      if (inWord) {
        words.push_back(std::move(word));
        word.clear();
        inWord = false;
      }
    } else if (c == '#' && !inWord) {
      break; // a comment starts a word
    } else {
      word += c;
      inWord = true;
    }
  }
  if (quoted) {
    throw std::invalid_argument("unclosed quote");
  }
  if (inWord) {
    words.push_back(std::move(word));
  }
  return words;
}

Result Commands::run(std::string_view line) {
  std::vector<std::string> args;
  try {
    args = splitWords(line);
  } catch (const std::invalid_argument &error) {
    return {false, error.what()};
  }
  if (args.empty()) {
    return {};
  }
  const std::string name = args.front();
  args.erase(args.begin());
  const auto it = commands_.find(name);
  if (it == commands_.end()) {
    return {false, "unknown command " + name + " (help lists them)"};
  }
  try {
    return it->second.run(args);
  } catch (const std::exception &error) {
    return {false, error.what()};
  }
}

void addSettingsCommands(Commands &commands, Stack &stack, std::function<void()> changed) {
  Registry &registry = stack.registry();
  Commands *self = &commands;

  commands.add({"help", "[COMMAND]", "lists the commands, or one command's usage",
                [self](std::span<const std::string> args) {
                  std::string out;
                  for (const auto &[name, command] : self->all()) {
                    if (args.empty() || args[0] == name) {
                      out += name + (command.usage.empty() ? "" : " " + command.usage) + "\n    " +
                             command.help + "\n";
                    }
                  }
                  if (out.empty()) {
                    return Result{false, "unknown command " + args[0]};
                  }
                  out.pop_back();
                  return Result{true, out};
                }});

  commands.add(
      {"set", "KEY=VALUE [KEY=VALUE ...]",
       "live edits, applied together before the next frame (load-phase ones need a restart)",
       [&stack, &registry, changed](std::span<const std::string> args) {
         if (args.empty()) {
           return Result{false, "set takes KEY=VALUE"};
         }
         // Check every pair before applying any: all or nothing.
         std::vector<std::pair<const Setting *, Value>> edits;
         for (const std::string &arg : args) {
           const size_t eq = arg.find('=');
           if (eq == std::string::npos || eq == 0) {
             return Result{false, "set takes KEY=VALUE (got " + arg + ")"};
           }
           const Setting *s = registry.find(arg.substr(0, eq));
           if (!s) {
             return Result{false, "unknown setting " + arg.substr(0, eq) + " (list shows them)"};
           }
           edits.emplace_back(s, registry.parse(*s, arg.substr(eq + 1)));
         }
         std::string out;
         bool live = false;
         for (const auto &[s, value] : edits) {
           const std::string key(s->spec.key);
           if (s->spec.phase == Phase::Load) {
             if (value == registry.get(*s)) {
               stack.unstage(key);
             } else {
               stack.stage(key, value);
             }
             out += key + "=" + registry.format(*s, value) + " (staged: needs a restart)\n";
           } else {
             stack.put(Layer::Live, key, value, "console");
             live = true;
             out += key + "=" + registry.format(*s, value) +
                    (s->spec.phase == Phase::Rebuild ? " (rebuild: waits for the GPU)\n" : "\n");
           }
         }
         if (live) {
           stack.resolve();
           changed();
         }
         out.pop_back();
         return Result{true, out};
       }});

  commands.add({"get", "KEY [KEY ...]", "a setting's value and where it came from",
                [&stack, &registry](std::span<const std::string> args) {
                  if (args.empty()) {
                    return Result{false, "get takes KEY"};
                  }
                  std::string out;
                  for (const std::string &key : args) {
                    const Setting *s = registry.find(key);
                    if (!s) {
                      return Result{false, "unknown setting " + key + " (list shows them)"};
                    }
                    out += key + "=" + registry.format(*s, registry.get(*s)) + "  (" +
                           layerName(stack.source(key)) + ": " + stack.origin(key) + ")";
                    if (const auto staged = stack.staged().find(key);
                        staged != stack.staged().end()) {
                      out += "  staged " + registry.format(*s, staged->second);
                    }
                    out += "\n";
                  }
                  out.pop_back();
                  return Result{true, out};
                }});

  commands.add({"reset", "KEY [KEY ...] | all", "drops live edits (and staged restarts)",
                [&stack, &registry, changed](std::span<const std::string> args) {
                  if (args.empty()) {
                    return Result{false, "reset takes KEY or all"};
                  }
                  std::vector<std::string> keys;
                  if (args[0] == "all") {
                    for (const auto &[key, entry] : stack.entries(Layer::Live)) {
                      keys.push_back(key);
                    }
                    for (const auto &[key, value] : stack.staged()) {
                      keys.push_back(key);
                    }
                  } else {
                    for (const std::string &key : args) {
                      if (!registry.find(key)) {
                        return Result{false, "unknown setting " + key};
                      }
                      keys.push_back(key);
                    }
                  }
                  for (const std::string &key : keys) {
                    stack.erase(Layer::Live, key);
                    stack.unstage(key);
                  }
                  stack.resolve();
                  changed();
                  return Result{true, "reset " + std::to_string(keys.size()) + " setting(s)"};
                }});

  commands.add({"list", "[FILTER]", "every setting (or those whose key contains FILTER)",
                [&stack, &registry](std::span<const std::string> args) {
                  std::string out;
                  for (const Setting *s : registry.sorted()) {
                    const std::string key(s->spec.key);
                    if (!args.empty() && key.find(args[0]) == std::string::npos) {
                      continue;
                    }
                    out += key + "=" + registry.format(*s, registry.get(*s)) + "  [" +
                           phaseName(s->spec.phase) + ", " + layerName(stack.source(key)) + "]\n";
                  }
                  if (out.empty()) {
                    return Result{false, "no setting matches"};
                  }
                  out.pop_back();
                  return Result{true, out};
                }});
}

} // namespace meridian::control
