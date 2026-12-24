#pragma once

// What lies around a place that moves, in squares, kept ready by threads of its own. Nobody waits
// for it in a frame: follow() hands over what has become ready and says what is left behind.

#include <meridian/math/vec3.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace meridian {

template <typename Thing>
class Around {
public:
  using Square = std::pair<int32_t, int32_t>; // east, south
  using Made = std::shared_ptr<const Thing>;
  // `make`: makes a square's thing; called on several threads at once. `wide`: a square's side, m.
  // `reach`: every square that comes so near is wanted, m. One is let go a square's width further
  // out, so that going to and fro along an edge makes nothing twice.
  Around(std::function<Made(Square)> make, float wide, float reach, unsigned threads = 2) : make_(std::move(make)), wide_(wide), reach_(reach) {
    for (unsigned i = 0; i < std::max(threads, 1u); ++i) {
      threads_.emplace_back([this](const std::stop_token &stop) { work(stop); });
    }
  }
  ~Around() {
    for (std::jthread &thread : threads_) {
      thread.request_stop();
    }
  }
  Around(const Around &) = delete;
  Around &operator=(const Around &) = delete;

  struct Change {
    std::vector<std::pair<Square, Made>> come;
    std::vector<Square> gone; // only such as had come
  };
  // `ahead`: where one will be in a moment; what is nearest to it is made first. Throws what making
  // something threw.
  Change follow(Vec3 at, Vec3 ahead) {
    Change change;
    std::erase_if(held_, [&](Square s) {
      const bool left = away(s, at) > reach_ + wide_;
      if (left) {
        change.gone.push_back(s);
      }
      return left;
    });
    const std::lock_guard lock(mutex_);
    if (failure_) {
      std::rethrow_exception(failure_);
    }
    want(at, ahead);
    for (auto &[square, thing] : ready_) {
      held_.insert(square);
      change.come.emplace_back(square, std::move(thing));
    }
    ready_.clear();
    return change;
  }
  // Whether everything within `near` metres has been handed over.
  bool ready(Vec3 at, float near) const {
    return std::ranges::all_of(within(at, near), [&](Square s) { return held_.contains(s); });
  }
  // Waits until everything within `near` metres is made: at the start, and after a jump. The next
  // follow() hands it over.
  void wait(Vec3 at, float near) {
    std::unique_lock lock(mutex_);
    want(at, at);
    const std::vector<Square> all = within(at, std::min(near, reach_));
    made_.wait(lock, [&] { return failure_ || std::ranges::all_of(all, [&](Square s) { return held_.contains(s) || ready_.contains(s); }); });
    if (failure_) {
      std::rethrow_exception(failure_);
    }
  }

private:
  float away(Square square, Vec3 at) const { // m, level, from its nearest edge
    const float west = static_cast<float>(square.first) * wide_, north = static_cast<float>(square.second) * wide_;
    return std::hypot(std::max({west - at.x, at.x - west - wide_, 0.0f}), std::max({north - at.z, at.z - north - wide_, 0.0f}));
  }
  std::vector<Square> within(Vec3 at, float reach) const {
    std::vector<Square> out;
    const auto square = [&](float along) { return static_cast<int32_t>(std::floor(along / wide_)); };
    for (int32_t j = square(at.z - reach); j <= square(at.z + reach); ++j) {
      for (int32_t i = square(at.x - reach); i <= square(at.x + reach); ++i) {
        if (away({i, j}, at) <= reach) {
          out.emplace_back(i, j);
        }
      }
    }
    return out;
  }
  void want(Vec3 at, Vec3 ahead) { // mutex_ held
    ahead_ = ahead;
    const float letGo = reach_ + wide_;
    std::erase_if(wanted_, [&](Square s) { return away(s, at) > letGo; });
    std::erase_if(ready_, [&](const auto &thing) { return away(thing.first, at) > letGo; });
    bool any = false;
    for (const Square s : within(at, reach_)) {
      if (!held_.contains(s) && !begun_.contains(s) && !ready_.contains(s)) {
        any = wanted_.insert(s).second || any;
      }
    }
    if (any) {
      more_.notify_all();
    }
  }
  void work(const std::stop_token &stop) {
    std::unique_lock lock(mutex_);
    while (more_.wait(lock, stop, [&] { return !wanted_.empty(); })) {
      const auto next = std::ranges::min_element(wanted_, {}, [&](Square s) { return away(s, ahead_); });
      const Square square = *next;
      wanted_.erase(next);
      begun_.insert(square);
      lock.unlock();
      Made thing;
      std::exception_ptr failure;
      try {
        thing = make_(square);
      } catch (...) {
        failure = std::current_exception();
      }
      lock.lock();
      begun_.erase(square);
      if (failure) {
        failure_ = failure;
      } else {
        ready_.emplace(square, std::move(thing)); // want() drops it if it isn't wanted any more
      }
      made_.notify_all();
    }
  }

  std::function<Made(Square)> make_;
  float wide_, reach_;
  std::set<Square> held_; // handed over; only the caller's thread touches it
  std::mutex mutex_;
  std::condition_variable_any more_, made_;
  std::set<Square> wanted_; // not begun
  std::set<Square> begun_;
  std::map<Square, Made> ready_; // made, not handed over
  std::exception_ptr failure_;
  Vec3 ahead_;
  std::vector<std::jthread> threads_; // last: they use the others
};

} // namespace meridian
