#include <meridian/world/store.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace meridian;

namespace {

struct Pose {
  float x = 0;
};
struct Speed {
  float v = 0;
};
struct Asleep {};
struct Name {
  std::string text; // owns memory
};
using Things = Store<Pose, Speed, Asleep, Name>;

// What the store should hold, kept the slow and plain way.
struct Plain {
  ThingKey key;
  std::optional<float> pose, speed;
  bool asleep = false;
  std::optional<std::string> name;
};

} // namespace

TEST_CASE("key: the land's squares come back as they went in, and none is another's") {
  std::vector<uint64_t> all;
  for (const int32_t layer : {0, 1, 13, kMostLayer}) {
    for (const int32_t i : {-kMostSquare, -1, 0, 1, 700, kMostSquare}) {
      for (const int32_t j : {-kMostSquare, -1, 0, 1, 700, kMostSquare}) {
        const LandSquare s{layer, i, j};
        REQUIRE(fits(s));
        CHECK(squareOf(keyOf(s)) == s);
        all.push_back(keyOf(s).value);
      }
    }
  }
  std::ranges::sort(all);
  CHECK(std::ranges::adjacent_find(all) == all.end());
  CHECK_FALSE(fits({kMostLayer + 1, 0, 0}));
  CHECK_FALSE(fits({0, kMostSquare + 1, 0}));
  CHECK_FALSE(squareOf(handKey(~0ull)).has_value());
  CHECK(handKey(0));
  // Written into saves: these numbers may never change.
  CHECK(keyOf({3, -2, 5}).value == 0x80037FFFFE800005ull);
}

TEST_CASE("store: holds what a plain list holds, through two hundred thousand random changes") {
  Things store;
  std::map<uint32_t, std::pair<Entity, Plain>> plain; // by the thing's index
  std::vector<Entity> gone;
  std::mt19937 random(7);
  const auto below = [&](uint32_t n) { return static_cast<uint32_t>(random() % n); };
  uint64_t nextKey = 1;
  for (int step = 0; step < 200000; ++step) {
    const uint32_t what = below(100);
    if (plain.empty() || what < 12) {
      const ThingKey key = below(3) == 0 ? ThingKey{} : what % 2 ? handKey(nextKey++) : keyOf({static_cast<int32_t>(below(5)), static_cast<int32_t>(nextKey++), -4});
      const Entity e = store.create(key);
      CHECK_FALSE(plain.contains(e.index));
      Plain made;
      made.key = key;
      plain[e.index] = {e, made};
      continue;
    }
    auto it = plain.lower_bound(below(plain.rbegin()->first + 1));
    auto &[e, p] = it->second;
    if (what < 22 && plain.size() > 300) {
      store.destroy(e);
      gone.push_back(e);
      plain.erase(it);
    } else if (what < 45) {
      if (p.pose) {
        store.remove<Pose>(e);
        p.pose.reset();
      } else {
        store.add(e, Pose{*(p.pose = static_cast<float>(step))});
      }
    } else if (what < 60) {
      if (p.speed) {
        store.get<Speed>(e).v += 1.0f;
        *p.speed += 1.0f;
      } else {
        store.add(e, Speed{*(p.speed = 0.5f * static_cast<float>(step))});
      }
    } else if (what < 75) {
      p.asleep ? store.remove<Asleep>(e) : void(store.add(e, Asleep{}));
      p.asleep = !p.asleep;
    } else if (what < 90) {
      if (p.name) {
        store.remove<Name>(e);
        p.name.reset();
      } else {
        store.add(e, Name{*(p.name = "a name too long to be kept in place, " + std::to_string(step))});
      }
    } else if (step % 50 == 0) { // hold all of it against all of it
      REQUIRE(store.size() == plain.size());
      size_t poses = 0, both = 0;
      for (const auto &[index, one] : plain) {
        const auto &[thing, should] = one;
        REQUIRE(store.alive(thing));
        REQUIRE(store.keyOf(thing) == should.key);
        REQUIRE((!should.key || store.find(should.key) == thing));
        REQUIRE(store.has<Pose>(thing) == should.pose.has_value());
        REQUIRE((!should.pose || store.get<Pose>(thing).x == *should.pose));
        REQUIRE(store.has<Speed>(thing) == should.speed.has_value());
        REQUIRE((!should.speed || store.get<Speed>(thing).v == *should.speed));
        REQUIRE(store.has<Asleep>(thing) == should.asleep);
        REQUIRE((!should.name || store.get<Name>(thing).text == *should.name));
        poses += should.pose ? 1 : 0;
        both += should.pose && should.speed && !should.asleep ? 1 : 0;
      }
      CHECK(store.count<Pose>() == poses);
      size_t seen = 0;
      store.each<Pose, Speed>([&](Entity thing, Pose &pose, const Speed &speed) {
        const Plain &should = plain.at(thing.index).second;
        CHECK(pose.x == *should.pose);
        CHECK(speed.v == *should.speed);
        seen += store.has<Asleep>(thing) ? 0 : 1;
      });
      CHECK(seen == both);
    }
  }
  CHECK(gone.size() > 5000);
  CHECK(std::ranges::none_of(gone, [&](Entity e) { return store.alive(e); }));
}

TEST_CASE("store: an old handle never means what took its place") {
  Things store;
  const Entity first = store.create(handKey(5));
  store.destroy(first);
  const Entity second = store.create(handKey(5));
  CHECK(second.index == first.index);
  CHECK_FALSE(store.alive(first));
  CHECK_FALSE(store.has<Pose>(first));
  CHECK(store.tryGet<Pose>(first) == nullptr);
  CHECK(store.find(handKey(5)) == second);
  CHECK_FALSE(store.alive(store.find(handKey(6))));
  CHECK_FALSE(store.alive(store.find({})));
}

TEST_CASE("store: what has changed is told once, in order, and not of what is gone") {
  Things store;
  const Entity a = store.create(), b = store.create(), c = store.create();
  const auto take = [&] {
    std::vector<uint32_t> out;
    store.takeChanged([&](Entity e) { out.push_back(e.index); });
    return out;
  };
  store.changed(c);
  store.changed(a);
  store.changed(c);
  store.changed(b);
  store.destroy(b);
  CHECK(take() == std::vector<uint32_t>{c.index, a.index});
  CHECK(take().empty());
  // Whoever takes b's place starts anew.
  const Entity d = store.create();
  CHECK(d.index == b.index);
  store.changed(d);
  CHECK(take() == std::vector<uint32_t>{d.index});
  store.takeChanged([](Entity) {});
  store.changed(a);
  store.takeChanged([&](Entity e) { store.changed(e); }); // told again while telling: next time
  CHECK(take() == std::vector<uint32_t>{a.index});
}

TEST_CASE("store: a copy is a world of its own") {
  Things store;
  const Entity e = store.create(handKey(9));
  store.add(e, Pose{1});
  Things before = store;
  store.get<Pose>(e).x = 2;
  store.add(e, Asleep{});
  CHECK(before.get<Pose>(e).x == 1);
  CHECK_FALSE(before.has<Asleep>(e));
  store = before; // undo
  CHECK(store.get<Pose>(e).x == 1);
  CHECK(store.find(handKey(9)) == e);
}

TEST_CASE("store: every misuse stops the program and says what is wrong") {
  const auto says = [](auto &&wrong) {
    int ends[2];
    REQUIRE(pipe(ends) == 0);
    const pid_t child = fork();
    if (child == 0) {
      dup2(ends[1], 2);
      dup2(ends[1], 1);
      Things store;
      const Entity e = store.create(handKey(1));
      store.add(e, Pose{});
      wrong(store, e);
      _exit(0);
    }
    close(ends[1]);
    std::string text;
    char part[512];
    for (ssize_t n = 0; (n = read(ends[0], part, sizeof(part))) > 0;) {
      text.append(part, static_cast<size_t>(n));
    }
    close(ends[0]);
    int how = 0;
    waitpid(child, &how, 0);
    CHECK_FALSE((WIFEXITED(how) && WEXITSTATUS(how) == 0));
    return text;
  };
  CHECK(says([](Things &s, Entity e) { s.get<Speed>(e); }).find("has no such component") != std::string::npos);
  CHECK(says([](Things &s, Entity e) { s.get<Speed>(e); }).find("Speed") != std::string::npos);
  CHECK(says([](Things &s, Entity e) { s.add(e, Pose{}); }).find("has this component already") != std::string::npos);
  CHECK(says([](Things &s, Entity e) { s.destroy(e); s.get<Pose>(e); }).find("is gone") != std::string::npos);
  CHECK(says([](Things &s, Entity) { s.create(handKey(1)); }).find("key 0000000000000001 already") != std::string::npos);
  CHECK(says([](Things &s, Entity) { s.each<Pose>([&](Entity e, Pose &) { s.destroy(e); }); }).find("inside each()") != std::string::npos);
  CHECK(says([](Things &s, Entity) { s.each<Pose>([&](Entity e, Pose &) { s.remove<Pose>(e); }); }).find("can't be removed") != std::string::npos);
}
