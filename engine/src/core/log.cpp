#include <meridian/core/log.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <fcntl.h>
#include <mutex>
#include <string_view>
#include <system_error>
#include <unistd.h>

#include <execinfo.h>

namespace meridian {
namespace {

using Clock = std::chrono::steady_clock;
const Clock::time_point gStart = Clock::now();

constexpr size_t kLines = 512;   // kept
constexpr size_t kLetters = 400; // of a line

// Plain memory of a fixed size: a crash handler may neither allocate nor lock.
struct Kept {
  LogLevel level;
  double seconds;
  char part[24];
  char text[kLetters];
};
std::array<Kept, kLines> gLines;
size_t gCount = 0; // ever written
std::mutex gLock;
std::FILE *gFile = nullptr;
char gCrashStart[512] = ""; // directory and the beginning of the name
char gNotes[static_cast<size_t>(CrashNote::Count)][256] = {};
constexpr const char *kNotes[] = {"program", "frame", "view", "step"};
constexpr const char *kLevels[] = {"", "WARNING ", "ERROR "};
volatile std::sig_atomic_t gRecorded = 0;

void put(int file, const char *text) {
  size_t left = std::strlen(text);
  while (left > 0) {
    const ssize_t wrote = write(file, text, left);
    if (wrote <= 0) {
      return;
    }
    text += wrote;
    left -= static_cast<size_t>(wrote);
  }
}

// Only calls that are allowed in a signal handler.
void writeCrashRecord(const char *why) {
  if (gRecorded != 0 || gCrashStart[0] == '\0') {
    return;
  }
  gRecorded = 1;
  char name[sizeof(gCrashStart) + 32];
  char digits[24];
  size_t count = 0;
  for (auto now = static_cast<unsigned long>(time(nullptr)); now > 0; now /= 10) {
    digits[count++] = static_cast<char>('0' + now % 10);
  }
  size_t at = std::strlen(gCrashStart);
  std::memcpy(name, gCrashStart, at);
  while (count > 0) {
    name[at++] = digits[--count];
  }
  std::memcpy(name + at, ".txt", 5);
  const int file = open(name, O_CREAT | O_WRONLY | O_TRUNC, 0644);
  if (file < 0) {
    return;
  }
  put(file, "The program went down: ");
  put(file, why);
  put(file, "\n\n");
  for (size_t note = 0; note < static_cast<size_t>(CrashNote::Count); ++note) {
    if (gNotes[note][0] != '\0') {
      put(file, kNotes[note]);
      put(file, ": ");
      put(file, gNotes[note]);
      put(file, "\n");
    }
  }
  put(file, "\nWhere it was:\n");
  void *frames[64];
  backtrace_symbols_fd(frames, backtrace(frames, 64), file);
  put(file, "\nThe last lines of its log:\n");
  const size_t written = gCount;
  for (size_t line = written > 80 ? written - 80 : 0; line < written; ++line) {
    const Kept &kept = gLines[line % kLines];
    put(file, kLevels[static_cast<size_t>(kept.level)]);
    put(file, kept.part);
    put(file, ": ");
    put(file, kept.text);
    put(file, "\n");
  }
  close(file);
  put(STDERR_FILENO, "Crash record: ");
  put(STDERR_FILENO, name);
  put(STDERR_FILENO, "\n");
}

void onSignal(int signal) {
  writeCrashRecord(signal == SIGSEGV  ? "memory that isn't its own (SIGSEGV)"
                   : signal == SIGBUS ? "memory that isn't there (SIGBUS)"
                   : signal == SIGFPE ? "arithmetic that can't be done (SIGFPE)"
                   : signal == SIGILL ? "an instruction the processor doesn't know (SIGILL)"
                                      : "it stopped itself (SIGABRT)");
  std::signal(signal, SIG_DFL);
  std::raise(signal);
}

[[noreturn]] void onTerminate() {
  if (const std::exception_ptr thrown = std::current_exception()) {
    try {
      std::rethrow_exception(thrown);
    } catch (const std::exception &error) {
      log(LogLevel::Error, "program", "%s", error.what());
      writeCrashRecord(error.what());
    } catch (...) {
      log(LogLevel::Error, "program", "something was thrown that is no exception");
      writeCrashRecord("something was thrown that is no exception");
    }
  }
  std::abort();
}

void say(LogLevel level, const char *part, const char *format, va_list arguments) {
  const std::scoped_lock lock(gLock);
  Kept &kept = gLines[gCount % kLines];
  kept.level = level;
  kept.seconds = std::chrono::duration<double>(Clock::now() - gStart).count();
  std::snprintf(kept.part, sizeof(kept.part), "%s", part);
  std::vsnprintf(kept.text, sizeof(kept.text), format, arguments);
  ++gCount;
  std::fprintf(level == LogLevel::Info ? stdout : stderr, "%s%s: %s\n", kLevels[static_cast<size_t>(level)], kept.part, kept.text);
  if (gFile != nullptr) {
    std::fprintf(gFile, "%9.3f %s%s: %s\n", kept.seconds, kLevels[static_cast<size_t>(level)], kept.part, kept.text);
    std::fflush(gFile);
  }
}

} // namespace

void log(LogLevel level, const char *part, const char *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  say(level, part, format, arguments);
  va_end(arguments);
}

std::vector<LogLine> recentLog(size_t most) {
  const std::scoped_lock lock(gLock);
  const size_t count = std::min({most, gCount, kLines});
  std::vector<LogLine> lines;
  lines.reserve(count);
  for (size_t line = gCount - count; line < gCount; ++line) {
    const Kept &kept = gLines[line % kLines];
    lines.push_back({kept.level, kept.seconds, kept.part, kept.text});
  }
  return lines;
}

bool keepLog(const std::filesystem::path &directory) {
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  std::filesystem::rename(directory / "log.txt", directory / "log-before.txt", error); // the first time there is none
  {
    const std::scoped_lock lock(gLock);
    if (gFile != nullptr) {
      std::fclose(gFile);
    }
    gFile = std::fopen((directory / "log.txt").c_str(), "w");
    if (gFile == nullptr) {
      return false;
    }
  }
  std::snprintf(gCrashStart, sizeof(gCrashStart), "%s", (directory / "crash-").c_str());
  void *frame[1];
  backtrace(frame, 1); // loads what it needs now, not in the handler
  std::set_terminate(onTerminate);
#if !defined(__SANITIZE_ADDRESS__) // its own report says more
  for (const int signal : {SIGSEGV, SIGBUS, SIGFPE, SIGILL}) {
    std::signal(signal, onSignal);
  }
#endif
  std::signal(SIGABRT, onSignal);
  return true;
}

void noteForCrash(CrashNote note, const char *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  std::vsnprintf(gNotes[static_cast<size_t>(note)], sizeof(gNotes[0]), format, arguments);
  va_end(arguments);
}

void assertionFailed(const char *condition, const char *file, int line, const char *format, ...) {
  char message[kLetters];
  va_list arguments;
  va_start(arguments, format);
  std::vsnprintf(message, sizeof(message), format, arguments);
  va_end(arguments);
  const std::string_view path(file);
  const size_t folder = path.rfind("/engine/") != std::string_view::npos ? path.rfind("/engine/") + 1 : 0;
  log(LogLevel::Error, "assert", "%s: %s (%s:%d)", message, condition, file + folder, line);
  char why[kLetters + 208];
  std::snprintf(why, sizeof(why), "%s: %.200s", message, condition);
  writeCrashRecord(why);
  std::abort();
}

} // namespace meridian
