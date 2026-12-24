#pragma once

// Things and their components: the ECS. Our own, chosen by trial: among a hundred thousand things of
// which few are awake it took two thirds of the time of the best known library, and a tenth of its
// time to compile (docs/history/designs/2026-12-24-engine-structure.md).
//
// Each component type has its values packed in one list, with the owner of each. The types are named
// where the store is declared: `Store<Pose, Body, Awake>`. Nothing is registered, nothing is hidden.
// Each thing may have a permanent key, and is found by it. What has changed is kept as a list, each
// thing once, for whoever has to be told. A store of plain components can be copied whole: that is
// what undo does.
//
// While each() runs, the components it goes over can't be added or removed, and no thing can come or
// go: collect first, change after. Every misuse stops the program with a message, in every build.

#include <meridian/core/log.h>
#include <meridian/world/key.h>

#include <algorithm>
#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace meridian {

// One thing. An old one never means a new thing that took its place.
struct Entity {
  uint32_t index = ~0u, generation = 0;
  bool operator==(const Entity &) const = default;
};

// From keys to things: open addressing, one step at a time, nothing left behind where one goes.
class KeyIndex {
public:
  void add(ThingKey key, Entity thing) {
    if ((count_ + 1) * 2 > slots_.size()) {
      grow();
    }
    size_t at = home(key);
    while (slots_[at].key) {
      at = next(at);
    }
    slots_[at] = {key, thing};
    ++count_;
  }
  const Entity *find(ThingKey key) const {
    if (slots_.empty()) {
      return nullptr;
    }
    for (size_t at = home(key); slots_[at].key; at = next(at)) {
      if (slots_[at].key == key) {
        return &slots_[at].thing;
      }
    }
    return nullptr;
  }
  void remove(ThingKey key) {
    if (slots_.empty()) {
      return;
    }
    size_t hole = home(key);
    while (slots_[hole].key != key) {
      if (!slots_[hole].key) {
        return;
      }
      hole = next(hole);
    }
    // Whoever had to step past the hole moves up.
    for (size_t at = next(hole); slots_[at].key; at = next(at)) {
      const size_t mask = slots_.size() - 1;
      if (((at - home(slots_[at].key)) & mask) >= ((at - hole) & mask)) {
        slots_[hole] = slots_[at];
        hole = at;
      }
    }
    slots_[hole] = {};
    --count_;
  }
  size_t size() const { return count_; }

private:
  struct Slot {
    ThingKey key;
    Entity thing;
  };
  size_t home(ThingKey key) const {
    uint64_t h = key.value ^ key.value >> 32;
    h *= 0x9E3779B97F4A7C15ull;
    return (h ^ h >> 29) & (slots_.size() - 1);
  }
  size_t next(size_t at) const { return (at + 1) & (slots_.size() - 1); }
  void grow() {
    std::vector<Slot> old(std::max<size_t>(slots_.size() * 2, 64));
    old.swap(slots_);
    count_ = 0;
    for (const Slot &slot : old) {
      if (slot.key) {
        add(slot.key, slot.thing);
      }
    }
  }

  std::vector<Slot> slots_;
  size_t count_ = 0;
};

template <typename... Components>
class Store {
  static_assert(sizeof...(Components) <= 32);
  template <typename T>
  static constexpr bool kKnown = (std::is_same_v<std::remove_const_t<T>, Components> || ...);
  template <typename T>
  static constexpr uint32_t bitOf() {
    static_assert(kKnown<T>, "this type isn't among the store's components: add it where the store is declared");
    uint32_t bit = 1, found = 0;
    ((found |= std::is_same_v<std::remove_const_t<T>, Components> ? bit : 0u, bit <<= 1), ...);
    return found;
  }

public:
  // ---- Things ----
  Entity create(ThingKey key = {}) {
    MERIDIAN_ASSERT(busy_ == 0, "a thing can't be made inside each(): collect first, change after");
    MERIDIAN_ASSERT(!key || !index_.find(key), "there is a thing with the key %016llx already", static_cast<unsigned long long>(key.value));
    uint32_t at = 0;
    if (free_.empty()) {
      at = static_cast<uint32_t>(rows_.size());
      rows_.emplace_back();
    } else {
      at = free_.back();
      free_.pop_back();
    }
    rows_[at].key = key;
    const Entity thing{at, rows_[at].generation};
    if (key) {
      index_.add(key, thing);
    }
    ++count_;
    return thing;
  }
  void destroy(Entity thing) {
    MERIDIAN_ASSERT(busy_ == 0, "a thing can't go inside each(): collect first, change after");
    Row &row = living(thing);
    ((row.has & bitOf<Components>() ? pool<Components>().remove(thing.index) : void()), ...);
    if (row.key) {
      index_.remove(row.key);
    }
    const uint32_t next = row.generation + 1;
    row = {};
    row.generation = next;
    free_.push_back(thing.index);
    --count_;
  }
  bool alive(Entity thing) const { return thing.index < rows_.size() && rows_[thing.index].generation == thing.generation; }
  size_t size() const { return count_; }

  ThingKey keyOf(Entity thing) const { return living(thing).key; }
  // The thing with this key; one that isn't alive() if there is none.
  Entity find(ThingKey key) const {
    const Entity *thing = key ? index_.find(key) : nullptr;
    return thing ? *thing : Entity{};
  }

  // ---- Components ----
  template <typename T>
  T &add(Entity thing, T value) {
    Row &row = living(thing);
    MERIDIAN_ASSERT((row.has & bitOf<T>()) == 0, "thing %u has this component already: %s", thing.index, name<T>());
    MERIDIAN_ASSERT((busy_ & bitOf<T>()) == 0, "each() is going over this component, it can't be added: %s", name<T>());
    row.has |= bitOf<T>();
    return pool<T>().add(thing.index, std::move(value));
  }
  template <typename T>
  void remove(Entity thing) {
    Row &row = living(thing);
    MERIDIAN_ASSERT((row.has & bitOf<T>()) != 0, "thing %u has no such component to remove: %s", thing.index, name<T>());
    MERIDIAN_ASSERT((busy_ & bitOf<T>()) == 0, "each() is going over this component, it can't be removed: %s", name<T>());
    pool<T>().remove(thing.index);
    row.has &= ~bitOf<T>();
  }
  template <typename T>
  bool has(Entity thing) const {
    return alive(thing) && (rows_[thing.index].has & bitOf<T>()) != 0;
  }
  template <typename T>
  T &get(Entity thing) {
    check<T>(thing);
    return pool<T>().at(thing.index);
  }
  template <typename T>
  const T &get(Entity thing) const {
    check<T>(thing);
    return pool<T>().at(thing.index);
  }
  template <typename T>
  T *tryGet(Entity thing) {
    return has<T>(thing) ? &pool<T>().at(thing.index) : nullptr;
  }
  template <typename T>
  size_t count() const {
    return pool<T>().owner.size();
  }

  // Everything that has all of these, led by the rarest: f(Entity, First &, Rest &...).
  template <typename First, typename... Rest, typename F>
  void each(F &&f) {
    constexpr uint32_t kNeed = (bitOf<First>() | ... | bitOf<Rest>());
    const std::vector<uint32_t> *lead = &pool<First>().owner;
    ((pool<Rest>().owner.size() < lead->size() ? void(lead = &pool<Rest>().owner) : void()), ...);
    const Busy busy(busy_, kNeed);
    for (uint32_t i = 0; i < lead->size(); ++i) {
      const uint32_t at = (*lead)[i];
      if ((rows_[at].has & kNeed) == kNeed) {
        f(Entity{at, rows_[at].generation}, near<First>(at, i), near<Rest>(at, i)...);
      }
    }
  }

  // ---- What has changed ----
  // Says that whoever draws, saves or hears this thing has to look again.
  void changed(Entity thing) {
    Row &row = living(thing);
    if (!std::exchange(row.told, true)) {
      changed_.push_back(thing);
    }
  }
  // Hands over every living thing that has changed since the last time, each once, in the order they did.
  template <typename F>
  void takeChanged(F &&f) {
    for (const Entity thing : std::exchange(changed_, {})) {
      if (alive(thing)) {
        rows_[thing.index].told = false;
        f(thing);
      }
    }
  }

private:
  struct Row {
    ThingKey key;
    uint32_t generation = 0;
    uint32_t has = 0;
    bool told = false;
  };
  template <typename T>
  struct Pool {
    static constexpr uint32_t kNone = ~0u;
    std::vector<uint32_t> place; // of a thing, in the two lists
    std::vector<uint32_t> owner;
    std::vector<T> value;

    T &at(uint32_t thing) { return value[place[thing]]; }
    const T &at(uint32_t thing) const { return value[place[thing]]; }
    T &add(uint32_t thing, T &&v) {
      if (thing >= place.size()) {
        place.resize(std::max<size_t>(thing + 1, place.size() * 2), kNone);
      }
      place[thing] = static_cast<uint32_t>(owner.size());
      owner.push_back(thing);
      return value.emplace_back(std::move(v));
    }
    void remove(uint32_t thing) { // the last takes its place
      const uint32_t hole = place[thing], last = owner.back();
      if (thing != last) {
        value[hole] = std::move(value.back());
      }
      owner[hole] = last;
      place[last] = hole;
      place[thing] = kNone;
      owner.pop_back();
      value.pop_back();
    }
  };
  struct Busy { // for as long as each() runs, whatever way it ends
    Busy(uint32_t &of, uint32_t with) : of_(of), before_(of) { of |= with; }
    ~Busy() { of_ = before_; }
    Busy(const Busy &) = delete;
    Busy &operator=(const Busy &) = delete;
    uint32_t &of_;
    uint32_t before_;
  };

  template <typename T>
  static constexpr const char *name() {
    return __PRETTY_FUNCTION__;
  }
  Row &living(Entity thing) {
    MERIDIAN_ASSERT(alive(thing), "thing %u (generation %u) is gone", thing.index, thing.generation);
    return rows_[thing.index];
  }
  const Row &living(Entity thing) const {
    MERIDIAN_ASSERT(alive(thing), "thing %u (generation %u) is gone", thing.index, thing.generation);
    return rows_[thing.index];
  }
  template <typename T>
  void check(Entity thing) const {
    MERIDIAN_ASSERT((living(thing).has & bitOf<T>()) != 0, "thing %u has no such component: %s", thing.index, name<T>());
  }
  template <typename T>
  Pool<std::remove_const_t<T>> &pool() {
    static_assert(kKnown<T>, "this type isn't among the store's components: add it where the store is declared");
    return std::get<Pool<std::remove_const_t<T>>>(pools_);
  }
  template <typename T>
  const Pool<std::remove_const_t<T>> &pool() const {
    return const_cast<Store *>(this)->template pool<T>();
  }
  // What comes and goes together lies in the same order: the leader's place is often right.
  template <typename T>
  T &near(uint32_t thing, uint32_t guess) {
    auto &of = pool<T>();
    return guess < of.owner.size() && of.owner[guess] == thing ? of.value[guess] : of.at(thing);
  }

  std::tuple<Pool<Components>...> pools_;
  std::vector<Row> rows_;
  std::vector<uint32_t> free_;
  std::vector<Entity> changed_;
  KeyIndex index_;
  size_t count_ = 0;
  uint32_t busy_ = 0;
};

} // namespace meridian
