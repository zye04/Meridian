#pragma once

// What the program says about itself: lines with a level and the part of the engine they come
// from, to the terminal and to a file, and a record of the moment it went down.
//
// Three kinds of trouble, three answers:
//   expected (a missing save, an unplugged screen): return a value that says so.
//   wrong data from outside (a broken file, a mistyped flag): throw std::runtime_error with the
//     file and the place in it.
//   a bug (this can't be): MERIDIAN_ASSERT. It stays on in release builds, writes the crash
//     record and stops: going on would only move the trouble to where nobody finds it.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace meridian {

enum class LogLevel : uint8_t { Info, Warning, Error };

struct LogLine {
  LogLevel level = LogLevel::Info;
  double seconds = 0; // since the program started
  std::string part;
  std::string text;
};

// One line, without its end. Any thread. Info goes to the standard output, the rest to the
// standard error.
[[gnu::format(printf, 3, 4)]] void log(LogLevel level, const char *part, const char *format, ...);

// The last lines, oldest first.
std::vector<LogLine> recentLog(size_t most = 200);

// Keeps the log in `directory`/log.txt from now on, the one before as log-before.txt, and writes a
// crash-*.txt there if the program goes down. False if it can't be written; the terminal goes on.
bool keepLog(const std::filesystem::path &directory);

// What the crash record says about where the program was. Cheap enough for every frame.
enum class CrashNote : uint8_t { Program, Frame, View, Step, Count };
[[gnu::format(printf, 2, 3)]] void noteForCrash(CrashNote note, const char *format, ...);

[[noreturn, gnu::format(printf, 4, 5)]] void assertionFailed(const char *condition, const char *file, int line, const char *format, ...);

} // namespace meridian

// `MERIDIAN_ASSERT(count <= room, "%zu records, room for %zu", count, room)`
#define MERIDIAN_ASSERT(condition, ...) \
  (static_cast<bool>(condition) ? static_cast<void>(0) : ::meridian::assertionFailed(#condition, __FILE__, __LINE__, __VA_ARGS__))
