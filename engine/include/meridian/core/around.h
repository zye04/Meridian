#pragma once

// What lies around some places that move, in squares, kept ready by threads of its own. Nobody waits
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
#include <span>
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
  // Every square within `reach` metres of `at` is wanted. `ahead`: where it will be in a moment; what
  // is nearest to that is made first.
  struct Centre {
    Vec3 at;
    float reach = 0;
    Vec3 ahead;
  };
  // `make`: makes a square's thing; called on several threads at once. `wide`: a square's side, m. A
  // square is let go a square's width further out than it is wanted, so that going to and fro along
  // an edge makes nothing twice.
  Around(std::function<Made(Square)> make, float wide, unsigned threads = 2) : make_(std::move(make)), wide_(wide) {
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
  // Throws what making something threw.
  Change follow(std::span<const Centre> centres) {
    Change change;
    const std::vector<Square> wanted = around(centres, 0.0f), kept = around(centres, wide_);
    std::erase_if(held_, [&](Square s) {
      const bool left = !std::ranges::binary_search(kept, s);
      if (left) {
        change.gone.push_back(s);
      }
      return left;
    });
    const std::lock_guard lock(mutex_);
    if (failure_) {
      std::rethrow_exception(failure_);
    }
    want(centres, wanted, kept);
    for (auto &[square, thing] : ready_) {
      held_.insert(square);
      change.come.emplace_back(square, std::move(thing));
    }
    ready_.clear();
    return change;
  }
  // Whether everything within `near` metres has been handed over.
  bool ready(Vec3 at, float near) const {
    bool all = true;
    within(at, near, [&](Square s) { all = all && held_.contains(s); });
    return all;
  }
  // Waits until everything that is wanted is made: at the start, and after a jump. The next follow()
  // hands it over.
  void wait(std::span<const Centre> centres) {
    const std::vector<Square> all = around(centres, 0.0f), kept = around(centres, wide_);
    std::unique_lock lock(mutex_);
    want(centres, all, kept);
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
  template <typename F>
  void within(Vec3 at, float reach, F &&f) const {
    const auto square = [&](float along) { return static_cast<int32_t>(std::floor(along / wide_)); };
    for (int32_t i = square(at.x - reach); i <= square(at.x + reach); ++i) {
      for (int32_t j = square(at.z - reach); j <= square(at.z + reach); ++j) {
        if (away({i, j}, at) <= reach) {
          f(Square{i, j});
        }
      }
    }
  }
  // All squares that any of them wants, `more` metres further out: in order, each once. (Hundreds of
  // stones may move at a time, most of them over the same ground.)
  std::vector<Square> around(std::span<const Centre> centres, float more) const {
    std::vector<Square> out;
    for (const Centre &c : centres) {
      within(c.at, c.reach + more, [&](Square s) { out.push_back(s); });
    }
    std::ranges::sort(out);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
  }
  void want(std::span<const Centre> centres, const std::vector<Square> &wanted, const std::vector<Square> &kept) { // mutex_ held
    ahead_.clear();
    for (const Centre &c : centres) {
      ahead_.push_back(c.ahead);
    }
    std::erase_if(wanted_, [&](Square s) { return !std::ranges::binary_search(kept, s); });
    std::erase_if(ready_, [&](const auto &thing) { return !std::ranges::binary_search(kept, thing.first); });
    bool any = false;
    for (const Square &s : wanted) {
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
      const auto next = std::ranges::min_element(wanted_, {}, [&](Square s) {
        float least = 1e30f;
        for (const Vec3 &ahead : ahead_) {
          least = std::min(least, away(s, ahead));
        }
        return least;
      });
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
  float wide_;
  std::set<Square> held_; // handed over; only the caller's thread touches it
  std::mutex mutex_;
  std::condition_variable_any more_, made_;
  std::set<Square> wanted_; // not begun
  std::set<Square> begun_;
  std::map<Square, Made> ready_; // made, not handed over
  std::exception_ptr failure_;
  std::vector<Vec3> ahead_;
  std::vector<std::jthread> threads_; // last: they use the others
};

} // namespace meridian
