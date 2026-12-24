#include <meridian/core/files.h>
#include <meridian/core/log.h>

#include <doctest/doctest.h>

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

using namespace meridian;

namespace {

std::string textOf(const std::filesystem::path &path) {
  std::stringstream text;
  text << std::ifstream(path).rdbuf();
  return text.str();
}

struct Folder {
  std::filesystem::path path = std::filesystem::temp_directory_path() / ("meridian-log-test-" + std::to_string(getpid()));
  Folder() { std::filesystem::create_directories(path); }
  ~Folder() { std::filesystem::remove_all(path); }
};

// Runs `act` in a process of its own, which is meant to go down; the crash record it leaves.
template <typename Act> std::string crashOf(const std::filesystem::path &folder, Act act) {
  std::fflush(nullptr);
  const pid_t child = fork();
  if (child == 0) {
    std::freopen("/dev/null", "w", stderr);
    std::freopen("/dev/null", "w", stdout);
    keepLog(folder);
    log(LogLevel::Info, "test", "the line before");
    noteForCrash(CrashNote::Frame, "%d", 42);
    act();
    _exit(0);
  }
  int status = 0;
  waitpid(child, &status, 0);
  CHECK(WIFSIGNALED(status));
  for (const auto &entry : std::filesystem::directory_iterator(folder)) {
    if (entry.path().filename().string().starts_with("crash-")) {
      return textOf(entry.path());
    }
  }
  return "";
}

} // namespace

TEST_CASE("log: lines are kept in order, with their level and part") {
  log(LogLevel::Info, "test", "one %d", 1);
  log(LogLevel::Warning, "test", "two");
  const std::vector<LogLine> lines = recentLog(2);
  REQUIRE(lines.size() == 2);
  CHECK(lines[0].text == "one 1");
  CHECK(lines[1].level == LogLevel::Warning);
  CHECK(lines[1].part == "test");
  CHECK(lines[0].seconds <= lines[1].seconds);
}

TEST_CASE("log: a line that is too long is cut, not written past its place") {
  log(LogLevel::Info, "a part whose name is far too long for it", "%s", std::string(5000, 'x').c_str());
  CHECK(recentLog(1)[0].text.size() == 399);
  CHECK(recentLog(1)[0].part.size() == 23);
}

TEST_CASE("crash record: a failed assertion says what, where and what came before") {
  const Folder folder;
  const int count = 3;
  const std::string record = crashOf(folder.path, [&] { MERIDIAN_ASSERT(count < 2, "%d stones, room for two", count); });
  CHECK(record.find("3 stones, room for two: count < 2") != std::string::npos);
  CHECK(record.find("frame: 42") != std::string::npos);
  CHECK(record.find("test: the line before") != std::string::npos);
  CHECK(record.find("tests/log_test.cpp") != std::string::npos);
}

TEST_CASE("crash record: an exception nobody caught gives its message") {
  const Folder folder;
  const std::string record = crashOf(folder.path, [] {
    [] () noexcept { throw std::runtime_error("the file is broken"); }();
  });
  CHECK(record.find("went down: the file is broken") != std::string::npos);
}

#if !defined(__SANITIZE_ADDRESS__)
TEST_CASE("crash record: memory that isn't its own") {
  const Folder folder;
  const std::string record = crashOf(folder.path, [] { std::raise(SIGSEGV); });
  CHECK(record.find("SIGSEGV") != std::string::npos);
  CHECK(record.find("Where it was:") != std::string::npos);
}
#endif

TEST_CASE("files: what is set by hand comes first, then what lies beside the program") {
  CHECK(std::filesystem::exists(programPath()));
  const std::filesystem::path built = "/nowhere/assets";
  CHECK(dataDirectory("MERIDIAN_TEST_DATA", "no-such-folder", built) == built); 
  setenv("MERIDIAN_TEST_DATA", "/set/by/hand", 1);
  CHECK(dataDirectory("MERIDIAN_TEST_DATA", "no-such-folder", built) == "/set/by/hand");
  unsetenv("MERIDIAN_TEST_DATA");
}
