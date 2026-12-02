#pragma once

#include <phi/core/Math.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/Bvh.hpp>
#include <phi/scene/Serialization.hpp>

#include <optional>
#include <unordered_map>
#include <vector>

namespace phi::physics {

// --- Components -----------------------------------------------------------------
// Bodies live in world space: their entity's Transform is their pose, so
// they must not have a Parent. Spheres spin from friction at their contacts
// (solid-sphere inertia), so they roll; boxes are posed by their Transform's
// rotation.

/// Makes an entity with a collider move under gravity and collisions.
struct RigidBody {
    Vec3 velocity{0.0f};
    /// Radians per second, about the axis it points along.
    Vec3 angularVelocity{0.0f};
    f32 mass = 1.0f;
    /// Bounciness: 0 stops dead on impact, 1 bounces back at full speed.
    f32 restitution = 0.4f;
    /// Coulomb friction coefficient against sliding.
    f32 friction = 0.4f;
    f32 gravityScale = 1.0f;
    /// Drag, per second: velocities decay as exp(-damping * t), whatever
    /// the step. Angular damping is what brings a rolling ball to rest
    /// (as rolling resistance would), at 2/7 of its rate since a rolling
    /// solid sphere keeps 2/7 of its motion in its spin; 0 keeps it rolling
    /// forever.
    f32 linearDamping = 0.0f;
    f32 angularDamping = 0.0f;

    /// Set by step(): position at the start of the last step, for
    /// interpolate(). Not meant to be written.
    Vec3 previousPosition{0.0f};
    Quat previousRotation{1.0f, 0.0f, 0.0f, 0.0f};
    bool hasPrevious = false;

    /// Set by step(): the body has rested long enough to sleep (see
    /// Settings::sleepSpeed). Giving it a velocity wakes it, as does wake().
    bool asleep = false;
    f32 restingTime = 0.0f;
};

/// Wakes a sleeping body, for when its surroundings change in a way step()
/// cannot see (the floor under it was removed, gravity changed...).
inline void wake(RigidBody& body) {
    body.asleep = false;
    body.restingTime = 0.0f;
}

/// Sphere centered on the entity, scaled by the largest Transform scale.
struct SphereCollider {
    f32 radius = 0.5f;
};

/// Box centered on the entity, oriented and scaled by its Transform. Without
/// a RigidBody it is static: floors, walls, ramps...
struct BoxCollider {
    Vec3 halfExtents{0.5f};
};

/// Upright vertical capsule centered on the entity (UE5 UCapsuleComponent).
/// Hemisphere centers sit at `position +/- (0, halfHeight, 0)`, giving a total
/// height of `2 * halfHeight + 2 * radius`.
struct CapsuleCollider {
    f32 radius = 0.35f;
    f32 halfHeight = 0.55f;
};

/// Bitmask collision filtering (UE5 Collision Channels). Entities without a
/// CollisionFilter default to layer 1 and collide with all layers (0xFFFFFFFF).
struct CollisionFilter {
    u32 layer = 1u;          ///< Layer bit(s) this entity belongs to.
    u32 mask = 0xFFFFFFFFu;  ///< Layer bits this entity collides with.
};

[[nodiscard]] inline bool filtersMatch(const CollisionFilter& a, const CollisionFilter& b) {
    return (a.layer & b.mask) != 0u && (b.layer & a.mask) != 0u;
}

/// Connects an entity's RigidBody to another entity (or to `worldAnchor` when
/// `target` is invalid) with a rigid rod, rope, or damped spring (UE5 PhysicsConstraint).
struct DistanceConstraint {
    ecs::Entity target;       ///< Second entity, or invalid to pin to `worldAnchor`.
    Vec3 worldAnchor{0.0f};   ///< Used when `target` is invalid.
    f32 restLength = 1.0f;
    /// 0 = rigid rod/rope constraint; > 0 = soft spring stiffness (N/m).
    f32 stiffness = 0.0f;
    /// Damping coefficient along the constraint axis.
    f32 damping = 0.2f;
    /// When true, acts as a flexible rope: only pulls when stretched past `restLength`.
    bool ropeOnly = false;
};

/// Turns a static collider (box or sphere, without RigidBody) into a zone
/// that bodies pass through, reporting when they enter and leave it:
/// finish lines, damage zones, checkpoints.
/// A static collider (box, without RigidBody) moved by the game or an
/// animation rather than by physics: a moving platform, a door, a lift.
/// Each step derives its velocity from how its Transform moved since the
/// last one, so bodies resting on it are carried along by friction and
/// pushed without sinking in. Move it in FixedUpdate for even motion.
struct Kinematic {
    /// Derived by step(): world velocity, and spin in radians per second.
    Vec3 velocity{0.0f};
    Vec3 angularVelocity{0.0f};
    Vec3 previousPosition{0.0f};
    Quat previousRotation{1.0f, 0.0f, 0.0f, 0.0f};
    bool hasPrevious = false;
};

struct Trigger {
    /// Bodies inside after the last step (maintained by step()).
    std::vector<ecs::Entity> inside;

    Trigger() = default;
    // Who is inside belongs to this zone: a copy (World::clone, say) starts
    // empty, so it reports what enters it rather than what left the
    // original. Moves keep it.
    Trigger(const Trigger&) {}
    Trigger& operator=(const Trigger& other) {
        if (this != &other) {
            inside.clear();
        }
        return *this;
    }
    Trigger(Trigger&&) noexcept = default;
    Trigger& operator=(Trigger&&) noexcept = default;
    ~Trigger() = default;
};

/// A body entering or leaving a Trigger.
struct TriggerEvent {
    ecs::Entity trigger;
    ecs::Entity body;
    bool entered = true;  ///< false: it left (or stopped existing).
};

struct Settings {
    Vec3 gravity{0.0f, -9.81f, 0.0f};
    /// Contacts below this impulse (N.s) are not reported. Resting bodies
    /// collide gently every step: the default keeps them out.
    f32 minimumContactImpulse = 0.5f;
    /// A body moving (and spinning, at its surface) slower than this, in
    /// m/s, for `sleepDelay` seconds falls asleep: it is no longer moved or
    /// tested against boxes, and acts as static to other bodies until one
    /// hits it faster than resting contact would. 0 disables sleeping.
    f32 sleepSpeed = 0.1f;
    f32 sleepDelay = 0.5f;
};

/// A collision resolved during a step.
struct Contact {
    ecs::Entity a;  ///< A dynamic body.
    ecs::Entity b;  ///< The other body or collider.
    Vec3 point{0.0f};
    Vec3 normal{0.0f};  ///< From a toward b.
    f32 impulse = 0.0f;  ///< Exchanged along the normal (N.s): how hard it hit.
};

/// Event published by the application for each reported contact.
struct Collision {
    Contact contact;
};

/// Advances every RigidBody of `world` by `dt` seconds (call it from
/// FixedUpdate with the fixed step): gravity, then collisions of dynamic
/// spheres with each other and with every (oriented) box and static sphere,
/// resolved with restitution and friction. Deterministic for a given world.
///
/// Dynamic bodies need a SphereCollider; boxes are static.
/// When `contacts` is given, the collisions resolved during the step are
/// appended to it (see Settings::minimumContactImpulse); when `triggers` is
/// given, bodies entering and leaving triggers are.
void step(ecs::World& world, f32 dt, const Settings& settings = {}, std::vector<Contact>* contacts = nullptr,
          std::vector<TriggerEvent>* triggers = nullptr);

/// Draws bodies between their last two steps: rebuilds each body's
/// WorldTransform from its positions mixed and rotations slerped by `alpha`, the
/// fraction of a fixed step accumulated since (FrameTime::fixedAlpha). Call
/// it after scene::updateWorldTransforms. Transform, the simulated pose, is
/// left alone, so motion looks smooth at any frame rate.
void interpolate(ecs::World& world, f32 alpha);

struct RayHit {
    ecs::Entity entity;
    f32 distance = 0.0f;  ///< Along the ray's direction.
    Vec3 point{0.0f};
    Vec3 normal{0.0f};    ///< Of the surface hit, facing the ray.
};

/// First collider (sphere or box, dynamic or static) the ray from `origin`
/// along the unit `direction` touches within `maxDistance`: shooting, line
/// of sight, ground checks. A ray starting inside a collider hits it at
/// distance 0. Of colliders hit at the same distance, the one with the
/// lowest entity index is reported.
[[nodiscard]] std::optional<RayHit> raycast(const ecs::World& world, const Vec3& origin,
                                            const Vec3& direction, f32 maxDistance = 1e30f,
                                            u32 layerMask = 0xFFFFFFFFu);

/// Returns every entity whose SphereCollider, BoxCollider, or CapsuleCollider
/// overlaps the sphere at `center` with `radius` and matches `layerMask`,
/// sorted by entity index.
[[nodiscard]] std::vector<ecs::Entity> overlapSphere(const ecs::World& world, const Vec3& center,
                                                     f32 radius, u32 layerMask = 0xFFFFFFFFu);

/// Sweeps a sphere of `radius` from `origin` along `direction` up to `maxDistance`,
/// returning the first collider hit matching `layerMask` (UE5 SweepSingleByChannel).
/// `RayHit::distance` is the travel distance of the sphere's center; `RayHit::point`
/// is the contact point on the hit surface.
[[nodiscard]] std::optional<RayHit> sphereCast(const ecs::World& world, const Vec3& origin,
                                               f32 radius, const Vec3& direction,
                                               f32 maxDistance = 1e30f,
                                               u32 layerMask = 0xFFFFFFFFu);

/// Persistent 3D BVH acceleration structure over all physics colliders in a
/// world (UE5 Chaos spatial acceleration / World Subsystem pattern).
/// Call `sync(world)` after moving colliders to incrementally update the BVH,
/// then issue O(log N) `raycast` and `overlapSphere` queries.
class SpatialIndex {
public:
    /// Synchronizes the BVH with all current Sphere, Box, and Capsule colliders
    /// in `world` (inserting new ones, updating moved ones, removing destroyed ones).
    void sync(const ecs::World& world);

    [[nodiscard]] std::optional<RayHit> raycast(const ecs::World& world, const Vec3& origin,
                                                const Vec3& direction, f32 maxDistance = 1e30f,
                                                u32 layerMask = 0xFFFFFFFFu) const;

    [[nodiscard]] std::vector<ecs::Entity> overlapSphere(const ecs::World& world, const Vec3& center,
                                                         f32 radius,
                                                         u32 layerMask = 0xFFFFFFFFu) const;

    [[nodiscard]] usize proxyCount() const { return bvh_.size(); }
    void clear();

private:
    scene::DynamicBvh bvh_;
    std::unordered_map<u32, scene::DynamicBvh::ProxyId> proxies_;  ///< entity index -> proxy id
};

struct MoveSettings {
    /// Steepest slope walked on, in radians; steeper ones act as walls.
    f32 maxSlope = 0.785398f;  // 45 degrees
    /// Maximum vertical step height the character can automatically climb
    /// (stairs, curbs; 0 disables step-up).
    f32 stepHeight = 0.0f;
    /// Gap kept from surfaces, so the next move does not start touching.
    f32 skin = 0.005f;
    /// Slides per move: a corner takes two.
    u32 iterations = 4;
};

struct MoveResult {
    Vec3 moved{0.0f};       ///< Where the entity actually went.
    bool grounded = false;  ///< Touched a walkable surface on the way.
    Vec3 groundNormal{0.0f, 1.0f, 0.0f};
    /// How the ground moves where the character touches it (a Kinematic
    /// platform); add it to the next move to ride along.
    Vec3 groundVelocity{0.0f};
    bool blocked = false;   ///< Something stopped part of the move.
};

/// Moves a kinematic character (an entity with a SphereCollider or
/// CapsuleCollider and no RigidBody) by `displacement`, colliding with boxes
/// (crates too), spheres, and capsules and sliding along what it meets: along a
/// wall, up a gentle slope, optionally climbing steps up to `stepHeight`, but
/// not up a steep wall. Falling onto a surface reports it as ground. Dynamic
/// bodies are obstacles too, and triggers are passed through. Writes the
/// entity's Transform position.
MoveResult moveAndSlide(ecs::World& world, ecs::Entity entity, const Vec3& displacement,
                        const MoveSettings& settings = {});

/// Third-person camera boom with collision probe and smooth lag interpolation
/// (UE5 USpringArmComponent). Attach to a camera entity and set `target` to the
/// character entity; `updateSpringArms` positions and orients the entity's
/// `scene::Transform`, pulling the boom inward when geometry blocks the view.
struct SpringArm {
    ecs::Entity target{};                ///< Character/pivot entity to follow.
    Vec3 targetOffset{0.0f, 1.5f, 0.0f}; ///< World-space offset from target origin.
    Vec3 socketOffset{0.0f};             ///< Local offset applied at the camera end.
    f32 targetArmLength = 4.0f;          ///< Desired distance behind the pivot (meters).
    f32 probeRadius = 0.25f;             ///< Clearance kept in front of obstructing walls.
    f32 lagSpeed = 10.0f;                ///< Exponential lag speed (<= 0 snaps immediately).
    f32 yaw = 0.0f;                      ///< Orbit yaw in radians.
    f32 pitch = -0.25f;                  ///< Orbit pitch in radians (negative looks down).
    u32 collisionMask = 0xFFFFFFFFu;     ///< CollisionFilter layer mask tested by probe.
    bool doCollisionTest = true;         ///< Pull camera forward when obstructed.
    f32 currentArmLength = 4.0f;         ///< Runtime smoothed arm length.
    Vec3 smoothedPivot{0.0f};            ///< Runtime lag-smoothed pivot.
    bool initialized = false;
};

/// Updates all SpringArm entities in `world`, probing for wall obstructions
/// (ignoring `arm.target` itself) and writing each arm's `scene::Transform`.
void updateSpringArms(ecs::World& world, f32 dt, const SpatialIndex* spatialIndex = nullptr);

/// Registers RigidBody, SphereCollider, BoxCollider, Kinematic and Trigger
/// with scene files.
void addComponentSerializers(scene::ComponentSerializers& serializers);

}  // namespace phi::physics
