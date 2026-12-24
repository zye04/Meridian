#include <meridian/terrain/ground_around.h>

#include <algorithm>
#include <cmath>

namespace meridian {

namespace {

constexpr float kWide = SolidGround::kWide;

} // namespace

GroundAround::GroundAround(std::shared_ptr<const SolidGround> ground, float reach, unsigned threads) : ground_(std::move(ground)), reach_(reach) {
  for (unsigned i = 0; i < std::max(threads, 1u); ++i) {
    threads_.emplace_back([this](const std::stop_token &stop) { work(stop); });
  }
}

GroundAround::~GroundAround() {
  for (std::jthread &thread : threads_) {
    thread.request_stop();
  }
}

float GroundAround::away(Square square, Vec3 at) {
  const float west = static_cast<float>(square.first) * kWide, north = static_cast<float>(square.second) * kWide;
  return std::hypot(std::max({west - at.x, at.x - west - kWide, 0.0f}), std::max({north - at.z, at.z - north - kWide, 0.0f}));
}

std::vector<GroundAround::Square> GroundAround::within(Vec3 at, float reach) {
  std::vector<Square> out;
  const auto square = [](float along) { return static_cast<int32_t>(std::floor(along / kWide)); };
  for (int32_t j = square(at.z - reach); j <= square(at.z + reach); ++j) {
    for (int32_t i = square(at.x - reach); i <= square(at.x + reach); ++i) {
      if (away({i, j}, at) <= reach) {
        out.emplace_back(i, j);
      }
    }
  }
  return out;
}

void GroundAround::want(Vec3 at, Vec3 ahead) {
  ahead_ = ahead;
  const float letGo = reach_ + kWide;
  std::erase_if(wanted_, [&](Square s) { return away(s, at) > letGo; });
  std::erase_if(ready_, [&](const auto &piece) { return away(piece.first, at) > letGo; });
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

GroundAround::Change GroundAround::follow(Vec3 at, Vec3 ahead) {
  Change change;
  for (const Square s : held_) {
    if (away(s, at) > reach_ + kWide) {
      change.gone.push_back(s);
    }
  }
  for (const Square s : change.gone) {
    held_.erase(s);
  }
  const std::lock_guard lock(mutex_);
  if (failure_) {
    std::rethrow_exception(failure_);
  }
  want(at, ahead);
  for (auto &[square, piece] : ready_) {
    held_.insert(square);
    change.come.push_back(std::move(piece));
  }
  ready_.clear();
  return change;
}

bool GroundAround::ready(Vec3 at, float near) const {
  return std::ranges::all_of(within(at, near), [&](Square s) { return held_.contains(s); });
}

void GroundAround::wait(Vec3 at, float near) {
  std::unique_lock lock(mutex_);
  want(at, at);
  const std::vector<Square> all = within(at, std::min(near, reach_));
  made_.wait(lock, [&] { return failure_ || std::ranges::all_of(all, [&](Square s) { return held_.contains(s) || ready_.contains(s); }); });
  if (failure_) {
    std::rethrow_exception(failure_);
  }
}

void GroundAround::work(const std::stop_token &stop) {
  std::unique_lock lock(mutex_);
  while (more_.wait(lock, stop, [&] { return !wanted_.empty(); })) {
    const auto next = std::ranges::min_element(wanted_, {}, [&](Square s) { return away(s, ahead_); });
    const Square square = *next;
    wanted_.erase(next);
    begun_.insert(square);
    lock.unlock();
    std::shared_ptr<const GroundPiece> piece;
    std::exception_ptr failure;
    try {
      piece = std::make_shared<const GroundPiece>(ground_->piece(square.first, square.second));
    } catch (...) {
      failure = std::current_exception();
    }
    lock.lock();
    begun_.erase(square);
    if (failure) {
      failure_ = failure;
    } else {
      ready_.emplace(square, std::move(piece)); // want() drops it if it isn't wanted any more
    }
    made_.notify_all();
  }
}

} // namespace meridian
