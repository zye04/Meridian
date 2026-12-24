#include <meridian/physics/physics.h>

#include <meridian/core/log.h>

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

namespace meridian {

namespace {

namespace layer {
// The ground is there twice: as fine as it is seen for whoever walks, with few triangles for what
// moves. A block a metre wide lies on over a hundred of the fine ones, and each costs.
constexpr JPH::ObjectLayer kStone = 0, kFineGround = 1, kGround = 2, kMoving = 3, kWalker = 4;
constexpr JPH::BroadPhaseLayer kStillThings(0), kMovingThings(1);
}

struct BroadLayers final : JPH::BroadPhaseLayerInterface {
  JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
  JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer of) const override { return of >= layer::kMoving ? layer::kMovingThings : layer::kStillThings; }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
  const char *GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override { return "layer"; }
#endif
};
// Still things never meet each other.
struct AgainstBroad final : JPH::ObjectVsBroadPhaseLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override { return a >= layer::kMoving || b == layer::kMovingThings; }
};
struct AgainstOther final : JPH::ObjectLayerPairFilter {
  bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
    const JPH::ObjectLayer still = std::min(a, b), moves = std::max(a, b);
    return moves == layer::kWalker ? still != layer::kGround : moves == layer::kMoving && still != layer::kFineGround;
  }
};

// What the library has to say.
void heard(const char *format, ...) {
  char text[512];
  va_list list;
  va_start(list, format);
  std::vsnprintf(text, sizeof(text), format, list);
  va_end(list);
  log(LogLevel::Warning, "physics", "%s", text);
}

void startLibrary() {
  static std::once_flag once;
  std::call_once(once, [] {
    JPH::RegisterDefaultAllocator();
    JPH::Trace = heard;
#ifdef JPH_ENABLE_ASSERTS
    JPH::AssertFailed = [](const char *expression, const char *message, const char *file, JPH::uint line) {
      assertionFailed(expression, file, static_cast<int>(line), "%s", message ? message : "in the physics library");
      return true;
    };
#endif
    JPH::Factory::sInstance = new JPH::Factory(); // for as long as the program runs
    JPH::RegisterTypes();
  });
}

constexpr float kGroundOff = 0.02f; // m: how far the ground for what moves may be from the fine one

JPH::Vec3 vec(Vec3 a) { return {a.x, a.y, a.z}; }
JPH::RVec3 place(Vec3 a) { return {JPH::Real(a.x), JPH::Real(a.y), JPH::Real(a.z)}; }
JPH::RVec3 place(Point a) { return {JPH::Real(a.x), JPH::Real(a.y), JPH::Real(a.z)}; }
JPH::Quat turn(Quat a) { return JPH::Quat(a.x, a.y, a.z, a.w).Normalized(); }
Vec3 vec(JPH::Vec3Arg a) { return {a.GetX(), a.GetY(), a.GetZ()}; }
Point point(JPH::RVec3Arg a) { return {static_cast<double>(a.GetX()), static_cast<double>(a.GetY()), static_cast<double>(a.GetZ())}; }

JPH::ShapeRefC made(const JPH::ShapeSettings &settings, const char *what) {
  const JPH::ShapeSettings::ShapeResult result = settings.Create();
  if (result.HasError()) {
    throw std::runtime_error(std::string("can't make ") + what + " solid: " + result.GetError().c_str());
  }
  return result.Get();
}

JPH::ShapeRefC meshOf(const std::vector<Vec3> &places, const std::vector<uint32_t> &indices, const char *what) {
  JPH::VertexList corners;
  corners.reserve(places.size());
  for (const Vec3 &p : places) {
    corners.push_back({p.x, p.y, p.z});
  }
  JPH::IndexedTriangleList triangles;
  triangles.reserve(indices.size() / 3);
  for (size_t t = 0; t < indices.size(); t += 3) {
    triangles.push_back({indices[t], indices[t + 1], indices[t + 2], 0});
  }
  JPH::MeshShapeSettings settings(std::move(corners), std::move(triangles));
  settings.mBuildQuality = JPH::MeshShapeSettings::EBuildQuality::FavorBuildSpeed;
  return made(settings, what);
}

} // namespace

struct Physics::Piece {
  int32_t i = 0, j = 0;
  Vec3 from;
  JPH::ShapeRefC fine, ground;
  struct Stone { // each a body of its own: one can go without the others
    ThingKey key;
    JPH::ShapeRefC shape;
    Vec3 at;
    JPH::Quat turn;
  };
  std::vector<Stone> stones;
};

struct Physics::Impl final : JPH::ContactListener, JPH::BodyActivationListener {
  struct Stone {
    JPH::ShapeRefC still; // its surface as it is
    JPH::ShapeRefC hull;  // what moves has to be convex
    float mass = 0;       // kg, at size 1
  };
  std::vector<std::vector<Stone>> stones; // of every kind, of every shape
  BroadLayers broad;
  AgainstBroad againstBroad;
  AgainstOther againstOther;
  JPH::PhysicsSystem system;
  JPH::TempAllocatorImplWithMallocFallback scratch{16u << 20};
  JPH::JobSystemThreadPool jobs{JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 2 - 1, 1, 6)};
  struct Placed {
    JPH::BodyID fine, ground;
    std::vector<ThingKey> stones;
  };
  std::map<std::pair<int32_t, int32_t>, Placed> pieces;
  std::unordered_map<uint64_t, JPH::BodyID> still; // stones at rest, by key
  bool changed = false; // since the tree of still things was last put in order
  std::mutex mutex; // contacts are told from several threads
  std::vector<Push> pushes;
  std::vector<uint64_t> woken;

  struct AsMoving final : JPH::ObjectLayerFilter { // what is still, for what moves
    bool ShouldCollide(JPH::ObjectLayer of) const override { return of == layer::kStone || of == layer::kGround; }
  };
  struct AsWalker final : JPH::ObjectLayerFilter {
    bool ShouldCollide(JPH::ObjectLayer of) const override { return of != layer::kGround; }
  };
  void order() {
    if (std::exchange(changed, false)) {
      system.OptimizeBroadPhase();
    }
  }
  void dropBody(JPH::BodyID body) {
    JPH::BodyInterface &bodies = system.GetBodyInterface();
    bodies.RemoveBody(body);
    bodies.DestroyBody(body);
  }
  const Stone &stone(const Shape &shape) const { return stones.at(shape.kind).at(shape.shape); }
  // A name with the first bit set is the key of a stone at rest; 0: the ground.
  static bool atRest(uint64_t name) { return name >> 63 != 0; }

  void OnBodyActivated(const JPH::BodyID &, uint64_t name) override {
    const std::lock_guard lock(mutex);
    woken.push_back(name);
  }
  void OnBodyDeactivated(const JPH::BodyID &, uint64_t) override {}
  // What has sunk into something at rest. A small slab under a heavy block is pressed into the ground
  // a little at every step; with its middle under the surface nothing would hold it any more, and
  // the shortest way out that a contact tells of is then through the bottom.
  std::vector<JPH::BodyID> sunk;
  static constexpr float kDeep = 0.02f; // m, what the solver itself allows
  void sinks(const JPH::Body &a, const JPH::Body &b, const JPH::ContactManifold &where) {
    if (where.mPenetrationDepth > kDeep && a.IsStatic() != b.IsStatic()) {
      const std::lock_guard lock(mutex);
      sunk.push_back(a.IsStatic() ? b.GetID() : a.GetID());
    }
  }
  // The ground always wins: the middle of whatever sinks stays over the surface above or under it
  // about as far as it is thick.
  void liftSunk() {
    std::sort(sunk.begin(), sunk.end());
    sunk.erase(std::unique(sunk.begin(), sunk.end()), sunk.end());
    JPH::BodyInterface &bodies = system.GetBodyInterface();
    constexpr float kFromAbove = 1.0f, kBelow = 2.0f; // m
    for (const JPH::BodyID body : sunk) {
      const JPH::RefConst<JPH::Shape> shape = bodies.GetShape(body);
      const JPH::RVec3 middle = bodies.GetCenterOfMassPosition(body);
      const JPH::RRayCast ray(middle + JPH::Vec3(0.0f, kFromAbove, 0.0f), {0.0f, -kFromAbove - kBelow, 0.0f});
      JPH::RayCastResult hit;
      if (!system.GetNarrowPhaseQuery().CastRay(ray, hit, {}, AsMoving())) {
        continue;
      }
      const JPH::RVec3 at = ray.GetPointOnRay(hit.mFraction);
      JPH::Vec3 out;
      {
        const JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), hit.mBodyID);
        out = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, at);
      }
      const float thick = shape->GetInnerRadius(), over = JPH::Vec3(middle - at).Dot(out), lacks = 0.8f * thick - over;
      if (out.GetY() <= 0.0f || lacks <= 0.0f) {
        continue;
      }
      // A little at a time, but at once where it is about to be lost.
      const float by = over < 0.3f * thick ? lacks : std::min(lacks, std::max(0.015f, 0.4f * lacks));
      bodies.SetPosition(body, bodies.GetPosition(body) + out * by, JPH::EActivation::DontActivate);
      const JPH::Vec3 velocity = bodies.GetLinearVelocity(body);
      if (const float into = velocity.Dot(out); into < 0.0f) {
        bodies.SetLinearVelocity(body, velocity - out * into);
      }
    }
    sunk.clear();
  }

  void OnContactPersisted(const JPH::Body &a, const JPH::Body &b, const JPH::ContactManifold &where, JPH::ContactSettings &) override { sinks(a, b, where); }
  void OnContactAdded(const JPH::Body &a, const JPH::Body &b, const JPH::ContactManifold &where, JPH::ContactSettings &) override {
    sinks(a, b, where);
    const bool first = a.IsStatic();
    const JPH::Body &rests = first ? a : b, &moves = first ? b : a;
    if (!rests.IsStatic() || !moves.IsDynamic() || !atRest(rests.GetUserData())) {
      return;
    }
    const JPH::RVec3 at = where.GetWorldSpaceContactPointOn1(0);
    const JPH::Vec3 into = first ? -where.mWorldSpaceNormal : where.mWorldSpaceNormal; // the normal goes from a to b
    const float fast = moves.GetPointVelocity(at).Dot(into);
    if (fast > 0.0f) {
      const std::lock_guard lock(mutex);
      pushes.push_back({ThingKey{rests.GetUserData()}, vec(into * (fast / moves.GetMotionProperties()->GetInverseMass())), point(at), false});
    }
  }
};

Physics::Physics(const std::vector<KindShape> &kinds) {
  startLibrary();
  impl_ = std::make_unique<Impl>();
  for (const KindShape &kind : kinds) {
    auto &shapes = impl_->stones.emplace_back();
    for (const KindShape::Shape &shape : kind.shapes) {
      Impl::Stone &stone = shapes.emplace_back();
      stone.still = meshOf(shape.places, shape.indices, "a stone");
      JPH::Array<JPH::Vec3> corners;
      for (const Vec3 &p : shape.places) {
        corners.push_back(vec(p));
      }
      JPH::ConvexHullShapeSettings hull(corners, 0.0f);
      hull.mDensity = 2600.0f; // kg to the cubic metre: rock
      // As few corners as make a stone of it: each costs, for every pair that touches.
      for (float off = 0.01f; off < 0.2f; off *= 1.4f) {
        hull.mHullTolerance = off * (shape.high - shape.low);
        hull.ClearCachedResult();
        stone.hull = made(hull, "a stone that moves");
        if (static_cast<const JPH::ConvexHullShape *>(stone.hull.GetPtr())->GetNumPoints() <= 32) {
          break;
        }
      }
      stone.mass = stone.hull->GetMassProperties().mMass;
    }
  }
  constexpr JPH::uint kMostBodies = 65536, kMostPairs = 65536, kMostContacts = 32768;
  impl_->system.Init(kMostBodies, 0, kMostPairs, kMostContacts, impl_->broad, impl_->againstBroad, impl_->againstOther);
  impl_->system.SetGravity({0.0f, -9.81f, 0.0f});
  impl_->system.SetContactListener(impl_.get());
  impl_->system.SetBodyActivationListener(impl_.get());
}

Physics::~Physics() {
  JPH::BodyIDVector all;
  impl_->system.GetBodies(all);
  for (const JPH::BodyID body : all) {
    impl_->dropBody(body);
  }
}

std::shared_ptr<const Physics::Piece> Physics::prepare(const GroundPiece &piece) const {
  auto out = std::make_shared<Piece>();
  out->i = piece.i;
  out->j = piece.j;
  out->from = piece.from;
  out->fine = meshOf(piece.places, piece.indices, "a piece of the ground");
  // Its rim stays as it is: the next piece begins there.
  std::vector<uint32_t> few(piece.indices.size());
  few.resize(meshopt_simplify(few.data(), piece.indices.data(), piece.indices.size(), &piece.places[0].x, piece.places.size(), sizeof(Vec3), 0, kGroundOff, meshopt_SimplifyErrorAbsolute | meshopt_SimplifyLockBorder, nullptr));
  out->ground = meshOf(piece.places, few, "a piece of the ground");
  for (const GroundPiece::Stone &stone : piece.stones) {
    Piece::Stone &its = out->stones.emplace_back();
    its.key = keyOf(stone.square);
    its.shape = new JPH::ScaledShape(impl_->stones.at(stone.one.kind).at(stone.shape).still, JPH::Vec3::sReplicate(stone.pose.scale));
    its.at = stone.pose.foot;
    its.turn = turn(stone.pose.turn());
  }
  return out;
}

void Physics::add(const Piece &piece, const std::function<bool(ThingKey)> &there) {
  remove(piece.i, piece.j);
  JPH::BodyInterface &bodies = impl_->system.GetBodyInterface();
  const auto still = [&](const JPH::Shape *shape, JPH::RVec3 at, JPH::Quat turned, uint64_t name, JPH::ObjectLayer in) {
    JPH::BodyCreationSettings settings(shape, at, turned, JPH::EMotionType::Static, in);
    settings.mFriction = 0.7f;
    settings.mUserData = name;
    const JPH::BodyID body = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
    MERIDIAN_ASSERT(!body.IsInvalid(), "no room for the ground at %d, %d: %zu pieces are there", piece.i, piece.j, impl_->pieces.size());
    return body;
  };
  Impl::Placed &placed = impl_->pieces[{piece.i, piece.j}];
  placed.fine = still(piece.fine, place(piece.from), JPH::Quat::sIdentity(), 0, layer::kFineGround);
  placed.ground = still(piece.ground, place(piece.from), JPH::Quat::sIdentity(), 0, layer::kGround);
  for (const Piece::Stone &stone : piece.stones) {
    if (there(stone.key)) {
      placed.stones.push_back(stone.key);
      impl_->still[stone.key.value] = still(stone.shape, place(stone.at), stone.turn, stone.key.value, layer::kStone);
    }
  }
  impl_->changed = true;
}

void Physics::remove(int32_t i, int32_t j) {
  const auto found = impl_->pieces.find({i, j});
  if (found == impl_->pieces.end()) {
    return;
  }
  for (const ThingKey stone : found->second.stones) {
    removeStone(stone);
  }
  impl_->dropBody(found->second.fine);
  impl_->dropBody(found->second.ground);
  impl_->pieces.erase(found);
  impl_->changed = true;
}

void Physics::removeStone(ThingKey stone) {
  const auto found = impl_->still.find(stone.value);
  if (found != impl_->still.end()) {
    impl_->dropBody(found->second);
    impl_->still.erase(found);
    impl_->changed = true;
  }
}

size_t Physics::pieces() const { return impl_->pieces.size(); }

float Physics::mass(const Shape &shape) const { return impl_->stone(shape).mass * shape.scale * shape.scale * shape.scale; }

Physics::Body Physics::addBody(const Shape &shape, const Motion &motion, uint64_t name) {
  JPH::BodyCreationSettings settings(new JPH::ScaledShape(impl_->stone(shape).hull, JPH::Vec3::sReplicate(shape.scale)), place(motion.at), turn(motion.turn), JPH::EMotionType::Dynamic, layer::kMoving);
  settings.mLinearVelocity = vec(motion.velocity);
  settings.mAngularVelocity = vec(motion.spin);
  settings.mUserData = name;
  settings.mFriction = 0.95f; // with the ground's: angular rock on rubble rests up to some 39 degrees, as scree does
  settings.mRestitution = 0.15f;
  settings.mAngularDamping = 0.15f; // rolls on soil, not on steel
  // The trial of 2026-12-24 lost 30 of 2,000 rolling stones through the ground without this, none with.
  settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
  const JPH::BodyID body = impl_->system.GetBodyInterface().CreateAndAddBody(settings, motion.awake ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
  MERIDIAN_ASSERT(!body.IsInvalid(), "no room for another body: %u are there", impl_->system.GetNumBodies());
  impl_->sunk.push_back(body); // the land's stones lie partly in the ground
  return body.GetIndexAndSequenceNumber();
}

void Physics::removeBody(Body body) {
  std::erase(impl_->sunk, JPH::BodyID(body));
  impl_->dropBody(JPH::BodyID(body));
}

Physics::Motion Physics::motion(Body body) const {
  const JPH::BodyID id(body);
  const JPH::BodyInterface &bodies = impl_->system.GetBodyInterface();
  JPH::RVec3 at;
  JPH::Quat turned;
  bodies.GetPositionAndRotation(id, at, turned);
  JPH::Vec3 velocity, spin;
  bodies.GetLinearAndAngularVelocity(id, velocity, spin);
  return {point(at), {turned.GetX(), turned.GetY(), turned.GetZ(), turned.GetW()}, vec(velocity), vec(spin), bodies.IsActive(id)};
}

void Physics::push(Body body, Vec3 impulse, Point at) { impl_->system.GetBodyInterface().AddImpulse(JPH::BodyID(body), vec(impulse), place(at)); }

void Physics::step() {
  impl_->order();
  impl_->liftSunk(); // since the last step, and what has just come
  const JPH::EPhysicsUpdateError error = impl_->system.Update(kStep, 1, &impl_->scratch, &impl_->jobs);
  if (error != JPH::EPhysicsUpdateError::None) {
    log(LogLevel::Warning, "physics", "more meets at once than there is room for (%u): some of it passes through", static_cast<unsigned>(error));
  }
}

size_t Physics::awake() const { return impl_->system.GetNumActiveBodies(JPH::EBodyType::RigidBody); }

std::vector<Physics::Push> Physics::takePushes() {
  const std::lock_guard lock(impl_->mutex);
  return std::exchange(impl_->pushes, {});
}

std::vector<uint64_t> Physics::takeWoken() {
  const std::lock_guard lock(impl_->mutex);
  std::vector<uint64_t> out = std::exchange(impl_->woken, {});
  std::ranges::sort(out); // several threads tell of them in any order
  return out;
}

std::optional<Physics::Hit> Physics::look(Point from, Vec3 along) const {
  impl_->order();
  const JPH::RRayCast ray(place(from), vec(along));
  JPH::RayCastResult hit;
  if (!impl_->system.GetNarrowPhaseQuery().CastRay(ray, hit, {}, Impl::AsWalker())) {
    return std::nullopt;
  }
  const JPH::RVec3 at = ray.GetPointOnRay(hit.mFraction);
  Hit out;
  out.at = point(at);
  const JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), hit.mBodyID);
  if (lock.Succeeded()) {
    out.normal = vec(lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, at));
    if (lock.GetBody().IsDynamic()) {
      out.name = lock.GetBody().GetUserData();
      out.body = hit.mBodyID.GetIndexAndSequenceNumber();
    } else if (Impl::atRest(lock.GetBody().GetUserData())) {
      out.stone = ThingKey{lock.GetBody().GetUserData()};
    }
  }
  return out;
}

std::optional<float> Physics::below(Vec3 from, float reach) const {
  impl_->order();
  JPH::RayCastResult hit;
  if (!impl_->system.GetNarrowPhaseQuery().CastRay(JPH::RRayCast(place(from), {0.0f, -reach, 0.0f}), hit, {}, Impl::AsWalker())) {
    return std::nullopt;
  }
  return hit.mFraction * reach;
}

struct Walker::Impl final : JPH::CharacterContactListener {
  Physics::Impl &world;
  Body body;
  JPH::Ref<JPH::CharacterVirtual> character;
  bool walks = false; // wants to go somewhere

  Impl(Physics::Impl &of, Body as) : world(of), body(as) {}

  // Who stands, stands: weight alone moves nobody down a slope one can walk on.
  void OnContactSolve(const JPH::CharacterVirtual *who, const JPH::BodyID &, const JPH::SubShapeID &, JPH::RVec3Arg, JPH::Vec3Arg normal, JPH::Vec3Arg contactVelocity, const JPH::PhysicsMaterial *,
                      JPH::Vec3Arg, JPH::Vec3 &velocity) override {
    if (!walks && contactVelocity.IsNearZero() && !who->IsSlopeTooSteep(normal)) {
      velocity = JPH::Vec3::sZero();
    }
  }
  // Whoever walks against a stone at rest pushes it.
  void OnContactAdded(const JPH::CharacterVirtual *, const JPH::CharacterContact &where, JPH::CharacterContactSettings &) override { pushed(where.mBodyB, where.mPosition, where.mContactNormal); }
  void OnContactPersisted(const JPH::CharacterVirtual *, const JPH::CharacterContact &where, JPH::CharacterContactSettings &) override { pushed(where.mBodyB, where.mPosition, where.mContactNormal); }
  void pushed(const JPH::BodyID &other, JPH::RVec3Arg at, JPH::Vec3Arg normal) {
    // What is under the feet is stood on, not pushed.
    if (!walks || std::abs(normal.GetY()) > 0.7f) {
      return;
    }
    const uint64_t name = world.system.GetBodyInterface().GetUserData(other);
    if (Physics::Impl::atRest(name)) {
      const JPH::Vec3 along = JPH::Vec3(-normal.GetX(), 0.0f, -normal.GetZ()).NormalizedOr(JPH::Vec3::sZero());
      world.pushes.push_back({ThingKey{name}, vec(along * (body.strength * Physics::kStep)), point(at), true}); // on the thread that walks: no step is under way
    }
  }
};

Walker::Walker(Physics &physics, Body body) : impl_(std::make_unique<Impl>(*physics.impl_, body)) {
  JPH::CharacterVirtualSettings settings;
  settings.mShape = new JPH::CapsuleShape(0.5f * body.tall - body.radius, body.radius);
  settings.mShapeOffset = {0.0f, 0.5f * body.tall, 0.0f};
  settings.mMaxSlopeAngle = JPH::DegreesToRadians(body.steepest);
  settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -body.radius);
  settings.mEnhancedInternalEdgeRemoval = true;
  settings.mMass = body.mass;
  settings.mMaxStrength = body.strength;
  impl_->character = new JPH::CharacterVirtual(&settings, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), 0, &impl_->world.system);
  impl_->character->SetListener(impl_.get());
}

Walker::~Walker() = default;

void Walker::put(Vec3 feet) {
  impl_->world.order();
  impl_->character->SetPosition(place(feet));
  impl_->character->SetLinearVelocity(JPH::Vec3::sZero());
  impl_->character->RefreshContacts(impl_->world.system.GetDefaultBroadPhaseLayerFilter(layer::kWalker), impl_->world.system.GetDefaultLayerFilter(layer::kWalker), {}, {}, impl_->world.scratch);
}

void Walker::move(Vec3 want, float jump, float seconds) {
  if (seconds <= 0.0f) {
    return;
  }
  Physics::Impl &world = impl_->world;
  world.order();
  JPH::CharacterVirtual &who = *impl_->character;
  impl_->walks = length(want) > 1e-3f;
  who.UpdateGroundVelocity();
  const JPH::Vec3 gravity = world.system.GetGravity(), ground = who.GetGroundVelocity();
  const float falls = who.GetLinearVelocity().GetY();
  const bool stands = who.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround && falls - ground.GetY() < 0.1f;
  JPH::Vec3 velocity = stands ? ground : JPH::Vec3(0.0f, falls, 0.0f);
  if (stands && jump > 0.0f) {
    velocity += JPH::Vec3(0.0f, jump, 0.0f);
    impl_->walks = true;
  }
  velocity += gravity * seconds;
  // What pushes into a slope too steep would only lift one up it.
  velocity += who.CancelVelocityTowardsSteepSlopes(JPH::Vec3(want.x, 0.0f, want.z));
  who.SetLinearVelocity(velocity);
  JPH::CharacterVirtual::ExtendedUpdateSettings how;
  how.mWalkStairsStepUp = {0.0f, impl_->body.step, 0.0f};
  if (jump > 0.0f) {
    how.mStickToFloorStepDown = JPH::Vec3::sZero();
  }
  who.ExtendedUpdate(seconds, gravity, how, world.system.GetDefaultBroadPhaseLayerFilter(layer::kWalker), world.system.GetDefaultLayerFilter(layer::kWalker), {}, {}, world.scratch);
}

Vec3 Walker::feet() const {
  const JPH::RVec3 at = impl_->character->GetPosition();
  return {static_cast<float>(at.GetX()), static_cast<float>(at.GetY()), static_cast<float>(at.GetZ())};
}

bool Walker::onGround() const { return impl_->character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround; }

} // namespace meridian
