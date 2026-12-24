#pragma once

// The solid ground around whoever walks, kept ready by threads of its own. Nobody waits for it in a
// frame: follow() hands over what has become ready and what is left behind.

#include <meridian/terrain/solid_ground.h>

#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace meridian {

class GroundAround {
public:
  using Square = std::pair<int32_t, int32_t>; // GroundPiece::i, j
  // `reach`: every piece that comes so near is wanted, m. One is let go a piece's width further out,
  // so that walking to and fro along an edge makes nothing twice.
  GroundAround(std::shared_ptr<const SolidGround> ground, float reach, unsigned threads = 2);
  ~GroundAround();
  GroundAround(const GroundAround &) = delete;
  GroundAround &operator=(const GroundAround &) = delete;

  struct Change {
    std::vector<std::shared_ptr<const GroundPiece>> come;
    std::vector<Square> gone; // only such as had come
  };
  // `ahead`: where one will be in a moment; pieces nearest to it are made first. Throws what making a
  // piece threw.
  Change follow(Vec3 at, Vec3 ahead);
  // Whether every piece within `near` metres has been handed over: before that nobody may fall.
  bool ready(Vec3 at, float near) const;
  // Waits until every piece within `near` metres is made: at the start, and after a jump. The next
  // follow() hands them over.
  void wait(Vec3 at, float near);

private:
  static float away(Square square, Vec3 at); // m, level, from its nearest edge
  static std::vector<Square> within(Vec3 at, float reach);
  void want(Vec3 at, Vec3 ahead); // mutex_ held
  void work(const std::stop_token &stop);

  std::shared_ptr<const SolidGround> ground_;
  float reach_;
  std::set<Square> held_; // handed over; only the caller's thread touches it

  std::mutex mutex_;
  std::condition_variable_any more_, made_;
  std::set<Square> wanted_; // not begun
  std::set<Square> begun_;
  std::map<Square, std::shared_ptr<const GroundPiece>> ready_; // made, not handed over
  std::exception_ptr failure_;
  Vec3 ahead_;
  std::vector<std::jthread> threads_; // last: they use the others
};

} // namespace meridian
