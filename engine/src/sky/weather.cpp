#include <meridian/sky/weather.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>

namespace meridian {
namespace {

float lerp(float a, float b, float t) { return a + (b - a) * t; }

float profileScale(float altitude) {
  return std::pow(std::max(altitude, 1.0f) / 10.0f, kWindShearExponent);
}

// Relative to the 10 m wind, which WindState describes.
float veerAngle(float altitude) {
  return kWindVeer * std::clamp((altitude - 10.0f) / (kWindVeerAltitude - 10.0f), 0.0f, 1.0f);
}

// The 10 m offset carried to `altitude`: scaled and veered like the
// velocity (both are time-invariant), in double.
std::pair<double, double> offsetAloft(double x, double z, float altitude) {
  const double angle = veerAngle(altitude);
  const double scale = profileScale(altitude);
  const double c = std::cos(angle);
  const double s = std::sin(angle);
  return {(x * c - z * s) * scale, (x * s + z * c) * scale};
}

} // namespace

WindState parseWind(std::string_view text, WindState wind) {
  float values[3] = {};
  int count = 0;
  const std::string all(text);
  for (size_t at = 0; at <= all.size() && count < 3; ++count) {
    const size_t end = std::min(all.find(',', at), all.size());
    const std::string part = all.substr(at, end - at);
    char *rest = nullptr;
    values[count] = std::strtof(part.c_str(), &rest);
    if (part.empty() || *rest != '\0' || !std::isfinite(values[count])) {
      count = 0;
      break;
    }
    at = end + 1;
    if (end == all.size()) {
      ++count;
      break;
    }
  }
  if (count == 0 || std::count(all.begin(), all.end(), ',') != count - 1 || values[0] < 0.0f ||
      values[0] > 60.0f || values[2] < 0.0f || values[2] > 1.0f) {
    throw std::invalid_argument("wind takes SPEED[,FROM[,GUSTINESS]]: 0..60 m/s, degrees "
                                "clockwise from north, 0..1");
  }
  wind.speed10m = values[0];
  if (count > 1) {
    const float from = values[1] * std::numbers::pi_v<float> / 180.0f;
    wind.direction = {-std::sin(from), 0.0f, std::cos(from)};
  }
  if (count > 2) {
    wind.gustiness = values[2];
  }
  return wind;
}

WeatherState weatherPreset(std::string_view name) {
  WeatherState state;
  if (name == "clear") {
    state.coverage = 0.0f;
    state.cover = {0.0f, 0.0f, 0.12f, 0.0f};
    state.wind.gustiness = 0.2f;
  } else if (name == "fair") {
    // The defaults: fair-weather cumulus.
  } else if (name == "scattered") {
    // Fair-weather cumulus, more of them, toward the Chlorophyll frames'
    // 30-40 % of the visible sky.
    state.coverage = 0.6f;
    state.cover = {0.42f, 0.0f, 0.35f, 0.0f};
  } else if (name == "broken") {
    state.coverage = 0.65f;
    state.type = 0.6f;
    state.cover = {0.72f, 0.2f, 0.0f, 0.0f};
    state.wind.speed10m = 6.0f;
    state.wind.gustiness = 0.45f;
  } else if (name == "overcast") {
    state.coverage = 1.0f;
    state.type = 0.0f;
    state.cover = {1.0f, 0.0f, 0.0f, 0.0f};
    state.wind.speed10m = 8.0f;
    state.wind.gustiness = 0.5f;
  } else if (name == "storm") {
    state.coverage = 0.7f;
    state.precipitation = 0.7f;
    state.cover = {0.15f, 0.0f, 0.0f, 0.28f};
    state.wind.speed10m = 7.0f;
    state.wind.gustiness = 0.7f;
  } else {
    throw std::invalid_argument("unknown weather preset " + std::string(name) +
                                " (use clear, fair, scattered, broken, overcast or storm)");
  }
  return state;
}

Vec3 windVelocityAt(const WindState &wind, float altitude) {
  const float angle = veerAngle(altitude);
  const float speed = wind.speed10m * profileScale(altitude);
  const float c = std::cos(angle);
  const float s = std::sin(angle);
  return {(wind.direction.x * c - wind.direction.z * s) * speed, 0.0f,
          (wind.direction.x * s + wind.direction.z * c) * speed};
}

SunBasis cloudShadowBasis(Vec3 sunDirection) {
  // Frisvad (2012), in double, on the axes cycled (x, y, z) -> (z, x, y),
  // which keeps the handedness and puts its one singular direction (its
  // -z) at the nadir, where the sun never lights anything.
  const Vec3 n = normalize(sunDirection);
  const double nx = n.z;
  const double ny = n.x;
  const double nz = n.y;
  if (nz < -0.9999999) {
    return {{-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, n * -1.0f};
  }
  const double a = 1.0 / (1.0 + nz);
  const double b = -nx * ny * a;
  auto world = [](double x, double y, double z) {
    return normalize(Vec3{static_cast<float>(y), static_cast<float>(z), static_cast<float>(x)});
  };
  return {world(1.0 - nx * nx * a, b, -nx), world(b, 1.0 - ny * ny * a, -ny), n * -1.0f};
}

BeerShadowTexel beerShadowTexel(std::span<const float> extinction, float start, float step) {
  BeerShadowTexel texel;
  float back = start;
  bool found = false;
  for (size_t i = 0; i < extinction.size(); ++i) {
    if (extinction[i] <= 0.0f) {
      continue;
    }
    const float near = start + static_cast<float>(i) * step;
    if (!found) {
      texel.front = near;
      found = true;
    }
    back = near + step;
    texel.maxOpticalDepth += extinction[i] * step;
  }
  if (found) {
    texel.meanExtinction = texel.maxOpticalDepth / (back - texel.front);
  }
  return texel;
}

float beerShadowTransmittance(const BeerShadowTexel &texel, float depth) {
  return std::exp(-std::min(texel.maxOpticalDepth,
                            texel.meanExtinction * std::max(0.0f, depth - texel.front)));
}

Weather::Weather(uint32_t seed, const WeatherState &start)
    : seed_(seed), from_(start), target_(start) {
  current_ = stateAtTime(0.0);
  history_.reserve(kWeatherHistoryCapacity);
  history_.push_back(
      {0.0f, current_.coverage, current_.type, current_.precipitation, current_.cover});
}

void Weather::setTarget(const WeatherState &target, float seconds) {
  from_ = current_;
  target_ = target;
  blendStart_ = now_;
  blendSeconds_ = std::max(seconds, 0.0f);
}

WeatherState Weather::stateAtTime(double t) const {
  const double u = blendSeconds_ > 0.0
                       ? std::clamp((t - blendStart_) / blendSeconds_, 0.0, 1.0)
                       : (t >= blendStart_ ? 1.0 : 0.0);
  // Smoothstep: zero slope at both ends, so the blend is C1 with the steady
  // states around it.
  const float s = static_cast<float>(u * u * (3.0 - 2.0 * u));
  WeatherState state;
  state.coverage = lerp(from_.coverage, target_.coverage, s);
  state.type = lerp(from_.type, target_.type, s);
  state.precipitation = lerp(from_.precipitation, target_.precipitation, s);
  for (uint32_t i = 0; i < kCloudHeights; ++i) {
    state.cover[i] = lerp(from_.cover[i], target_.cover[i], s);
  }
  state.wind.speed10m = lerp(from_.wind.speed10m, target_.wind.speed10m, s);
  state.wind.gustiness = lerp(from_.wind.gustiness, target_.wind.gustiness, s);
  // Turn along the shorter arc; a lerp of the vectors would pass through
  // zero on a reversal.
  const float a0 = std::atan2(from_.wind.direction.z, from_.wind.direction.x);
  const float a1 = std::atan2(target_.wind.direction.z, target_.wind.direction.x);
  const float delta = std::remainder(a1 - a0, 2.0f * std::numbers::pi_v<float>);
  const float angle = a0 + delta * s;
  state.wind.direction = {std::cos(angle), 0.0f, std::sin(angle)};
  return state;
}

void Weather::update(double gameSeconds) {
  if (gameSeconds < now_) {
    return;
  }
  while (substepTime_ + kWeatherSubstep <= gameSeconds) {
    // Midpoint rule: exact for linear changes, and the same value the
    // extrapolation below uses, so offsets stay continuous.
    const WindState wind = stateAtTime(substepTime_ + 0.5 * kWeatherSubstep).wind;
    const double step = wind.speed10m * kWeatherSubstep;
    substepOffsetX_ += wind.direction.x * step;
    substepOffsetZ_ += wind.direction.z * step;
    substepTravel_ += step;
    substepTime_ += kWeatherSubstep;
    if (substepTravel_ >= nextSampleTravel_) {
      if (history_.size() == kWeatherHistoryCapacity) {
        history_.erase(history_.begin());
      }
      const WeatherState state = stateAtTime(substepTime_);
      history_.push_back({static_cast<float>(substepTravel_), state.coverage, state.type,
                          state.precipitation, state.cover});
      nextSampleTravel_ =
          (std::floor(substepTravel_ / kWeatherHistoryInterval) + 1.0) * kWeatherHistoryInterval;
    }
  }
  now_ = gameSeconds;
  current_ = stateAtTime(now_);
  const double partial = now_ - substepTime_;
  const WindState wind = stateAtTime(substepTime_ + 0.5 * partial).wind;
  offsetX_ = substepOffsetX_ + wind.direction.x * wind.speed10m * partial;
  offsetZ_ = substepOffsetZ_ + wind.direction.z * wind.speed10m * partial;
  travel_ = substepTravel_ + wind.speed10m * partial;
}

const WeatherState &Weather::current() const { return current_; }

WeatherState Weather::stateAt(Vec3 worldPosition) const {
  const Vec3 direction = current_.wind.direction;
  const double downwind = static_cast<double>(worldPosition.x) * direction.x +
                          static_cast<double>(worldPosition.z) * direction.z +
                          kFrontLineUpwind;
  WeatherState state = current_;
  if (downwind <= 0.0) {
    return state;
  }
  const double travel = travel_ - downwind;
  const WeatherHistorySample newest{static_cast<float>(travel_), current_.coverage,
                                    current_.type, current_.precipitation, current_.cover};
  const WeatherHistorySample *older = &history_.front();
  const WeatherHistorySample *newer = &newest;
  if (travel <= older->travel) {
    newer = older;
  } else if (travel < history_.back().travel) {
    const auto next = std::upper_bound(
        history_.begin(), history_.end(), travel,
        [](double t, const WeatherHistorySample &sample) { return t < sample.travel; });
    newer = &*next;
    older = &*(next - 1);
  } else {
    older = &history_.back();
  }
  // Clamped at the ends (no span), and float rounding can leave the newest
  // sample at the current travel.
  const double span = static_cast<double>(newer->travel) - older->travel;
  const float t =
      span > 0.0 ? static_cast<float>(std::clamp((travel - older->travel) / span, 0.0, 1.0))
                 : 0.0f;
  state.coverage = lerp(older->coverage, newer->coverage, t);
  state.type = lerp(older->type, newer->type, t);
  state.precipitation = lerp(older->precipitation, newer->precipitation, t);
  for (uint32_t i = 0; i < kCloudHeights; ++i) {
    state.cover[i] = lerp(older->cover[i], newer->cover[i], t);
  }
  return state;
}

Vec3 Weather::windOffset(float altitude) const {
  const auto [x, z] = offsetAloft(offsetX_, offsetZ_, altitude);
  return {static_cast<float>(x), 0.0f, static_cast<float>(z)};
}

Vec3 Weather::windOffsetModulo(float altitude, double period) const {
  const auto [x, z] = offsetAloft(offsetX_, offsetZ_, altitude);
  auto wrap = [&](double v) {
    const double r = std::fmod(v, period);
    return static_cast<float>(r < 0.0 ? r + period : r);
  };
  return {wrap(x), 0.0f, wrap(z)};
}

double Weather::travel() const { return travel_; }

double Weather::time() const { return now_; }

uint32_t Weather::seed() const { return seed_; }

std::span<const WeatherHistorySample> Weather::history() const { return history_; }

} // namespace meridian
