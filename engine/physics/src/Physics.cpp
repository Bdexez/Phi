#include <phi/physics/Physics.hpp>

#include "BoxDynamics.hpp"
#include "Geometry.hpp"

#include <phi/scene/Components.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <vector>

namespace phi::physics {
namespace {

using scene::Transform;
using namespace detail;

CollisionFilter filterOf(const ecs::ComponentPool<CollisionFilter>* pool, u32 entityIndex) {
    if (pool != nullptr) {
        if (const CollisionFilter* f = pool->tryGet(entityIndex)) {
            return *f;
        }
    }
    return CollisionFilter{};
}

/// Exact analytical ray vs upright vertical capsule (segment [center - h*Y, center + h*Y], radius r).
std::optional<std::pair<f32, Vec3>> rayCapsule(const Vec3& origin, const Vec3& direction, f32 maxDistance,
                                               const Vec3& center, f32 radius, f32 halfHeight) {
    if (!finite(center) || !std::isfinite(radius) || !std::isfinite(halfHeight) || radius <= 0.0f) {
        return std::nullopt;
    }
    const f32 h = std::max(halfHeight, 0.0f);
    const Vec3 capBottom = center - Vec3(0.0f, h, 0.0f);
    const Vec3 capTop = center + Vec3(0.0f, h, 0.0f);

    // Check if ray starts inside the capsule.
    const Vec3 closestToOrigin(center.x, std::clamp(origin.y, capBottom.y, capTop.y), center.z);
    if (glm::dot(origin - closestToOrigin, origin - closestToOrigin) <= radius * radius) {
        return std::pair<f32, Vec3>{0.0f, -direction};
    }

    f32 bestT = maxDistance + 1.0f;
    Vec3 bestNormal(0.0f);
    bool found = false;

    const auto consider = [&](f32 t, const Vec3& n) {
        if (t >= 0.0f && t <= maxDistance && (!found || t < bestT)) {
            bestT = t;
            bestNormal = n;
            found = true;
        }
    };

    // Cylindrical shaft intersection (clamped to [capBottom.y, capTop.y]).
    if (h > 1e-6f) {
        const f32 ox = origin.x - center.x;
        const f32 oz = origin.z - center.z;
        const f32 dx = direction.x;
        const f32 dz = direction.z;
        const f32 a = dx * dx + dz * dz;
        const f32 b = 2.0f * (ox * dx + oz * dz);
        const f32 c = ox * ox + oz * oz - radius * radius;
        const f32 disc = b * b - 4.0f * a * c;
        if (a > 1e-8f && disc >= 0.0f) {
            const f32 t = (-b - std::sqrt(disc)) / (2.0f * a);
            if (t >= 0.0f && t <= maxDistance) {
                const f32 y = origin.y + direction.y * t;
                if (y >= capBottom.y && y <= capTop.y) {
                    const Vec3 n = glm::normalize(Vec3(ox + dx * t, 0.0f, oz + dz * t));
                    consider(t, n);
                }
            }
        }
    }

    // Hemisphere caps (top and bottom spheres).
    for (const Vec3& capCenter : {capBottom, capTop}) {
        const Vec3 toCenter = capCenter - origin;
        const f32 along = glm::dot(toCenter, direction);
        const f32 missSq = glm::dot(toCenter, toCenter) - along * along;
        if (along >= 0.0f && missSq <= radius * radius) {
            const f32 t = along - std::sqrt(std::max(radius * radius - missSq, 0.0f));
            if (t >= 0.0f && t <= maxDistance) {
                const Vec3 hit = origin + direction * t;
                consider(t, glm::normalize(hit - capCenter));
            }
        }
    }

    if (!found) {
        return std::nullopt;
    }
    return std::pair<f32, Vec3>{bestT, bestNormal};
}

/// Closest-point contact between an upright vertical capsule and an OBB.
/// Returns contact normal pointing from capsule toward box (matching sphereBoxContact).
std::optional<Penetration> capsuleBoxContact(const Box& box, const Vec3& center, f32 radius,
                                             f32 halfHeight) {
    if (halfHeight <= 1e-5f) {
        return sphereBoxContact(box, center, radius);
    }
    const Vec3 a = center - Vec3(0.0f, halfHeight, 0.0f);
    const Vec3 b = center + Vec3(0.0f, halfHeight, 0.0f);
    const Quat toLocal = glm::conjugate(box.rotation);
    const Vec3 localA = toLocal * (a - box.center);
    const Vec3 localB = toLocal * (b - box.center);

    // Squared distance from segment [localA, localB] to local AABB [-box.half, +box.half].
    const auto boxDistSq = [&](f32 t) {
        const Vec3 p = glm::mix(localA, localB, t);
        const Vec3 clamped = glm::clamp(p, -box.half, box.half);
        const Vec3 diff = p - clamped;
        return glm::dot(diff, diff);
    };
    // Distance squared to a convex box is unimodal along a segment: ternary search converges rapidly.
    f32 lo = 0.0f;
    f32 hi = 1.0f;
    for (int iter = 0; iter < 14; ++iter) {
        const f32 m1 = lo + (hi - lo) / 3.0f;
        const f32 m2 = hi - (hi - lo) / 3.0f;
        if (boxDistSq(m1) <= boxDistSq(m2)) {
            hi = m2;
        } else {
            lo = m1;
        }
    }
    const f32 bestT = 0.5f * (lo + hi);

    // Evaluate deepest contact among bestT and both hemisphere endpoints.
    std::optional<Penetration> deepest;
    for (const f32 t : {bestT, 0.0f, 1.0f}) {
        if (const auto c = sphereBoxContact(box, glm::mix(a, b, t), radius)) {
            if (!deepest || c->depth > deepest->depth) {
                deepest = c;
            }
        }
    }
    return deepest;
}

struct Sphere {
    ecs::Entity entity;
    Vec3 center;
    f32 radius;
    RigidBody* body;  ///< Null for static spheres.
    Transform* transform;  ///< Stable during a step: nothing is added to the world.
    CollisionFilter filter;
};

/// One side of a contact: its body (null for static colliders) and the arm
/// from its center to the contact point.
struct ContactSide {
    RigidBody* body;
    Vec3 arm;
    f32 radius;  ///< Of the sphere, for its inertia; 0 for boxes.
    Vec3 surfaceVelocity{0.0f};  ///< A static side's motion there (Kinematic).
};

f32 inverseMass(const ContactSide& side) {
    return side.body != nullptr && side.body->mass > 0.0f ? 1.0f / side.body->mass : 0.0f;
}

/// Inverse moment of inertia of a solid sphere (2/5 m r^2), 0 when static.
f32 inverseInertia(const ContactSide& side) {
    const f32 inverse = inverseMass(side);
    return inverse > 0.0f && side.radius > 0.0f ? inverse / (0.4f * side.radius * side.radius) : 0.0f;
}

Vec3 contactVelocity(const ContactSide& side) {
    return side.body != nullptr ? side.body->velocity + glm::cross(side.body->angularVelocity, side.arm)
                                : side.surfaceVelocity;
}

/// Applies the impulse separating two bodies along `normal` (from a to b),
/// with restitution and friction at the contact point, which also spins
/// them, and returns the normal impulse (0 when they were already
/// separating). Static sides have no RigidBody.
f32 resolve(const ContactSide& a, const ContactSide& b, const Vec3& normal) {
    const f32 inverseA = inverseMass(a);
    const f32 inverseB = inverseMass(b);
    const f32 inverseSum = inverseA + inverseB;
    if (inverseSum <= 0.0f) {
        return 0.0f;
    }
    // For spheres the arms lie along the normal, so spin does not change
    // the approach speed.
    const Vec3 relative = contactVelocity(b) - contactVelocity(a);
    const f32 approaching = glm::dot(relative, normal);
    if (approaching >= 0.0f) {
        return 0.0f;  // already separating
    }
    const f32 restitution =
        std::min(a.body != nullptr ? a.body->restitution : 1.0f, b.body != nullptr ? b.body->restitution : 1.0f);
    const f32 impulse = -(1.0f + restitution) * approaching / inverseSum;
    if (a.body != nullptr) a.body->velocity -= normal * (impulse * inverseA);
    if (b.body != nullptr) b.body->velocity += normal * (impulse * inverseB);

    // Friction: oppose sliding at the contact point, at most mu times the
    // normal impulse. Its effective mass includes the spheres' inertia, so
    // a sliding ball ends up rolling.
    Vec3 tangent = relative - normal * approaching;
    const f32 sliding = glm::length(tangent);
    if (sliding > 1e-6f) {
        tangent /= sliding;
        const f32 friction =
            std::sqrt((a.body != nullptr ? a.body->friction : 0.5f) * (b.body != nullptr ? b.body->friction : 0.5f));
        const f32 inverseAInertia = inverseInertia(a);
        const f32 inverseBInertia = inverseInertia(b);
        const f32 effective = inverseSum + inverseAInertia * glm::dot(a.arm, a.arm) +
                              inverseBInertia * glm::dot(b.arm, b.arm);
        const f32 tangential = std::min(sliding / effective, friction * impulse);
        const Vec3 push = tangent * tangential;  // on a; b gets the opposite
        if (a.body != nullptr) {
            a.body->velocity += push * inverseA;
            a.body->angularVelocity += glm::cross(a.arm, push) * inverseAInertia;
        }
        if (b.body != nullptr) {
            b.body->velocity -= push * inverseB;
            b.body->angularVelocity += glm::cross(b.arm, -push) * inverseBInertia;
        }
    }
    return impulse;
}

/// Moves spheres out of overlap: only most of the depth, which keeps
/// resting contacts from jittering.
void separate(Sphere& a, Sphere* b, const Vec3& normal, f32 depth) {
    constexpr f32 kSlop = 0.001f;
    constexpr f32 kShare = 0.8f;
    const f32 correction = std::max(depth - kSlop, 0.0f) * kShare;
    const f32 inverseA = a.body != nullptr && a.body->mass > 0.0f ? 1.0f / a.body->mass : 0.0f;
    const f32 inverseB = b != nullptr && b->body != nullptr && b->body->mass > 0.0f ? 1.0f / b->body->mass : 0.0f;
    const f32 inverseSum = inverseA + inverseB;
    if (inverseSum <= 0.0f) {
        return;
    }
    a.center -= normal * (correction * inverseA / inverseSum);
    if (b != nullptr) {
        b->center += normal * (correction * inverseB / inverseSum);
    }
}

}  // namespace

void step(ecs::World& world, f32 dt, const Settings& settings, std::vector<Contact>* contacts,
          std::vector<TriggerEvent>* triggers) {
    if (dt <= 0.0f) {
        return;
    }
    const auto report = [&](ecs::Entity a, ecs::Entity b, const Vec3& point, const Vec3& normal, f32 impulse) {
        if (contacts != nullptr && impulse >= settings.minimumContactImpulse && impulse > 0.0f) {
            contacts->push_back({a, b, point, normal, impulse});
        }
    };

    // Gather: dynamic and static spheres, static boxes.
    auto* rigidBodies = world.storage<RigidBody>();
    const auto* kinematics = world.storage<Kinematic>();
    const auto* filters = world.storage<CollisionFilter>();
    std::vector<Sphere> spheres;
    world.view<Transform, const SphereCollider>().exclude<Trigger>().each(
        [&](ecs::Entity entity, Transform& transform, const SphereCollider& collider) {
            spheres.push_back({entity, transform.position, collider.radius * largestScale(transform),
                               rigidBodies != nullptr ? rigidBodies->tryGet(entity.index) : nullptr, &transform,
                               filterOf(filters, entity.index)});
        });
    std::vector<Box> boxes;
    // Kinematic colliders: their velocity is how they moved since last step.
    world.view<const Transform, Kinematic>().each([&](const Transform& transform, Kinematic& motion) {
        if (motion.hasPrevious && dt > 0.0f) {
            motion.velocity = (transform.position - motion.previousPosition) / dt;
            const Quat turn = glm::normalize(transform.rotation) * glm::conjugate(glm::normalize(motion.previousRotation));
            const Quat shortest = turn.w < 0.0f ? -turn : turn;  // the short way round
            const f32 angle = glm::angle(shortest);
            motion.angularVelocity = angle > 1e-6f ? glm::axis(shortest) * (angle / dt) : Vec3(0.0f);
        }
        if (!finite(motion.velocity) || !finite(motion.angularVelocity)) {
            motion.velocity = Vec3(0.0f);
            motion.angularVelocity = Vec3(0.0f);
        }
        motion.previousPosition = transform.position;
        motion.previousRotation = transform.rotation;
        motion.hasPrevious = true;
    });
    world.view<const Transform, const BoxCollider>().exclude<RigidBody, Trigger>().each(
        [&](ecs::Entity entity, const Transform& transform, const BoxCollider& collider) {
            boxes.push_back(makeBox(entity, transform, collider,
                                    kinematics != nullptr ? kinematics->tryGet(entity.index) : nullptr));
        });

    // Sleeping bodies have zero velocity; one that has been given some
    // since was woken by its owner.
    const bool sleeping = settings.sleepSpeed > 0.0f;
    // So is one resting on a moving platform: it must ride along.
    std::vector<const Box*> moving;
    for (const Box& box : boxes) {
        if (box.velocity != Vec3(0.0f) || box.angularVelocity != Vec3(0.0f)) {
            moving.push_back(&box);
        }
    }
    const auto onMoving = [&](const Vec3& center, f32 radius) {
        return std::any_of(moving.begin(), moving.end(), [&](const Box* box) {
            return finite(center) && sphereBoxContact(*box, center, radius + 0.05f).has_value();
        });
    };
    for (Sphere& sphere : spheres) {
        if (sphere.body != nullptr && sphere.body->asleep &&
            (!sleeping || sphere.body->velocity != Vec3(0.0f) || sphere.body->angularVelocity != Vec3(0.0f) ||
             onMoving(sphere.center, sphere.radius))) {
            wake(*sphere.body);
        }
    }
    const auto isAsleep = [](const Sphere& sphere) { return sphere.body != nullptr && sphere.body->asleep; };
    // Faster than resting contact: what gravity adds in one step, and some.
    const f32 wakeSpeed = 2.0f * glm::length(settings.gravity) * dt + settings.sleepSpeed;

    // Integrate (semi-implicit Euler).
    for (Sphere& sphere : spheres) {
        if (sphere.body != nullptr) {
            sphere.body->previousPosition = sphere.center;
            sphere.body->previousRotation = sphere.transform->rotation;
            sphere.body->hasPrevious = true;
            if (sphere.body->asleep) {
                continue;
            }
            sphere.body->velocity += settings.gravity * (sphere.body->gravityScale * dt);
            if (sphere.body->linearDamping > 0.0f) {
                sphere.body->velocity *= std::exp(-sphere.body->linearDamping * dt);
            }
            if (sphere.body->angularDamping > 0.0f) {
                sphere.body->angularVelocity *= std::exp(-sphere.body->angularDamping * dt);
            }
            sphere.center += sphere.body->velocity * dt;
        }
    }

    // Colliders that stopped being finite (a NaN from a bad scene file or a
    // blown-up simulation) are left out: they would poison the grid and
    // break the sort below. Such bodies stay where they were.
    std::erase_if(spheres, [&](const Sphere& sphere) {
        return !finite(sphere.center) || !std::isfinite(sphere.radius) || sphere.radius < 0.0f;
    });
    std::erase_if(boxes, [&](const Box& box) {
        return !finite(box.boundsMin) || !finite(box.boundsMax) || !finite(box.half);
    });

    // Spheres against static boxes using a 3D SAH DynamicBvh broadphase.
    // Candidates are sorted back into their original box order so resolution
    // remains 100% deterministic.
    const bool anyAwakeSphere =
        !boxes.empty() && std::any_of(spheres.begin(), spheres.end(), [](const Sphere& s) {
            return s.body != nullptr && !s.body->asleep;
        });
    if (anyAwakeSphere) {
        scene::DynamicBvh boxBvh(0.0f);
        for (u32 i = 0; i < boxes.size(); ++i) {
            (void)boxBvh.insert(ecs::Entity{i, 0}, scene::Aabb{boxes[i].boundsMin, boxes[i].boundsMax});
        }
        std::vector<u32> candidates;
        const auto gather = [&](const Vec3& low, const Vec3& high) {
            candidates.clear();
            boxBvh.queryAabb(scene::Aabb{low, high}, [&](scene::DynamicBvh::ProxyId, ecs::Entity tag) {
                candidates.push_back(tag.index);
            });
            std::sort(candidates.begin(), candidates.end());
        };
        for (Sphere& sphere : spheres) {
            if (sphere.body == nullptr || sphere.body->asleep) {
                continue;
            }
            // A correction moves the sphere by less than its radius: a margin of
            // one radius keeps every box it may touch this step.
            const f32 reach = sphere.radius * 2.0f;

            // Fast spheres could pass through a thin box between two steps:
            // follow their path and stop it a little inside the first box it
            // meets, so the contact below resolves the impact.
            const Vec3 from = sphere.body->previousPosition;
            const Vec3 travel = sphere.center - from;
            if (const f32 length = glm::length(travel); length > sphere.radius * 0.5f) {
                const Vec3 direction = travel / length;
                gather(glm::min(from, sphere.center) - Vec3(reach), glm::max(from, sphere.center) + Vec3(reach));
                f32 nearest = length;
                for (const u32 boxIndex : candidates) {
                    const Box& box = boxes[boxIndex];
                    if (!filtersMatch(sphere.filter, filterOf(filters, box.entity.index))) {
                        continue;
                    }
                    // The box grown by the radius is a little larger than the
                    // swept sphere's true reach at edges and corners, hence the
                    // check of an actual contact where the path enters it. Paths
                    // starting in contact (rolling on a floor) are left alone.
                    const auto hit = rayBox(box, from, direction, nearest, sphere.radius);
                    if (hit && hit->distance > 0.0f &&
                        sphereBoxContact(box, from + direction * hit->distance, sphere.radius * 1.01f + 1e-3f)) {
                        nearest = hit->distance;
                    }
                }
                if (nearest < length) {
                    sphere.center = from + direction * std::min(nearest + sphere.radius * 0.02f, length);
                }
            }

            gather(sphere.center - Vec3(reach), sphere.center + Vec3(reach));

            for (const u32 boxIndex : candidates) {
                const Box& box = boxes[boxIndex];
                if (!filtersMatch(sphere.filter, filterOf(filters, box.entity.index))) {
                    continue;
                }
                const auto contact = sphereBoxContact(box, sphere.center, sphere.radius);
                if (!contact) {
                    continue;
                }
                const Vec3 normal = contact->normal;
                const f32 depth = contact->depth;
                separate(sphere, nullptr, normal, depth);
                report(sphere.entity, box.entity, sphere.center + normal * sphere.radius, normal,
                       resolve({sphere.body, normal * sphere.radius, sphere.radius},
                               {nullptr, Vec3(0.0f), 0.0f, box.velocityAt(sphere.center + normal * sphere.radius)}, normal));
            }
        }
    }

    // Sphere pairs: sort and sweep along X.
    std::vector<usize> order(spheres.size());
    for (usize i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](usize a, usize b) {
        const f32 left = spheres[a].center.x - spheres[a].radius;
        const f32 right = spheres[b].center.x - spheres[b].radius;
        return left != right ? left < right : a < b;  // stable tie-break: deterministic
    });
    for (usize i = 0; i < order.size(); ++i) {
        Sphere& a = spheres[order[i]];
        for (usize j = i + 1; j < order.size(); ++j) {
            Sphere& b = spheres[order[j]];
            if (b.center.x - b.radius > a.center.x + a.radius) {
                break;  // no later sphere reaches back to a
            }
            const bool aMoves = a.body != nullptr && !a.body->asleep;
            const bool bMoves = b.body != nullptr && !b.body->asleep;
            if (!aMoves && !bMoves) {
                continue;
            }
            if (!filtersMatch(a.filter, b.filter)) {
                continue;
            }
            const Vec3 offset = b.center - a.center;
            const f32 distance = glm::length(offset);
            const f32 reach = a.radius + b.radius;
            if (distance >= reach) {
                continue;
            }
            const Vec3 normal = distance > 1e-6f ? offset / distance : Vec3(0.0f, 1.0f, 0.0f);
            // A hit wakes a sleeper; merely resting on it leaves it asleep,
            // and static, so piles can sleep.
            Sphere* sleeper = isAsleep(a) ? &a : isAsleep(b) ? &b : nullptr;
            if (sleeper != nullptr) {
                const Vec3 mover = (sleeper == &a ? b : a).body->velocity;
                if (std::abs(glm::dot(mover, normal)) > wakeSpeed) {
                    wake(*sleeper->body);
                    sleeper = nullptr;
                }
            }
            RigidBody* bodyA = sleeper == &a ? nullptr : a.body;
            RigidBody* bodyB = sleeper == &b ? nullptr : b.body;
            if (sleeper == &a) {
                separate(b, nullptr, -normal, reach - distance);
            } else {
                separate(a, sleeper == &b ? nullptr : &b, normal, reach - distance);
            }
            const f32 impulse =
                resolve({bodyA, normal * a.radius, a.radius}, {bodyB, -normal * b.radius, b.radius}, normal);
            // Reported from the dynamic body's side.
            if (a.body != nullptr) {
                report(a.entity, b.entity, a.center + normal * a.radius, normal, impulse);
            } else {
                report(b.entity, a.entity, b.center - normal * b.radius, -normal, impulse);
            }
        }
    }

    // Dynamic boxes, against the same static boxes and every sphere.
    std::vector<SphereShape> shapes;
    shapes.reserve(spheres.size());
    for (const Sphere& sphere : spheres) {
        shapes.push_back({sphere.entity, sphere.center, sphere.radius, sphere.body});
    }
    stepBoxes(world, dt, settings, boxes, shapes, contacts);

    // Triggers: which bodies overlap each zone now, compared with before.
    if (const auto* triggerPool = world.storage<Trigger>(); triggerPool != nullptr && triggerPool->size() > 0) {
        std::vector<Box> crates;
        world.view<const Transform, const BoxCollider, const RigidBody>().exclude<Trigger>().each(
            [&](ecs::Entity entity, const Transform& transform, const BoxCollider& collider, const RigidBody&) {
                const Box crate = makeBox(entity, transform, collider);
                if (finite(crate.boundsMin) && finite(crate.boundsMax)) {
                    crates.push_back(crate);
                }
            });
        const auto* boxColliders = world.storage<BoxCollider>();
        const auto* sphereColliders = world.storage<SphereCollider>();
        world.view<const Transform, Trigger>().each([&](ecs::Entity zone, const Transform& transform, Trigger& trigger) {
            const auto* box = boxColliders != nullptr ? boxColliders->tryGet(zone.index) : nullptr;
            const auto* ball = sphereColliders != nullptr ? sphereColliders->tryGet(zone.index) : nullptr;
            const std::optional<Box> zoneBox =
                box != nullptr ? std::optional(makeBox(zone, transform, *box)) : std::nullopt;
            const f32 zoneRadius = ball != nullptr ? ball->radius * largestScale(transform) : 0.0f;
            std::vector<ecs::Entity> inside;
            for (const Sphere& sphere : spheres) {
                if (sphere.body == nullptr) {
                    continue;
                }
                bool overlaps = false;
                if (zoneBox) {
                    overlaps = sphereBoxContact(*zoneBox, sphere.center, sphere.radius).has_value();
                } else if (ball != nullptr) {
                    const f32 reach = zoneRadius + sphere.radius;
                    overlaps = glm::dot(sphere.center - transform.position, sphere.center - transform.position) <
                               reach * reach;
                }
                if (overlaps) {
                    inside.push_back(sphere.entity);
                }
            }
            for (const Box& crate : crates) {
                const bool overlaps = zoneBox ? boxesOverlap(*zoneBox, crate)
                                              : ball != nullptr && sphereBoxContact(crate, transform.position, zoneRadius);
                if (overlaps) {
                    inside.push_back(crate.entity);
                }
            }
            if (triggers != nullptr) {
                const auto contains = [](const std::vector<ecs::Entity>& list, ecs::Entity entity) {
                    return std::find(list.begin(), list.end(), entity) != list.end();
                };
                for (const ecs::Entity entity : inside) {
                    if (!contains(trigger.inside, entity)) {
                        triggers->push_back({zone, entity, true});
                    }
                }
                for (const ecs::Entity entity : trigger.inside) {
                    if (!contains(inside, entity)) {
                        triggers->push_back({zone, entity, false});
                    }
                }
            }
            trigger.inside = std::move(inside);
        });
    }

    // Bodies that kept still long enough fall asleep.
    if (sleeping) {
        for (const Sphere& sphere : spheres) {
            RigidBody* body = sphere.body;
            if (body == nullptr || body->asleep) {
                continue;
            }
            const f32 surfaceSpin = glm::length(body->angularVelocity) * sphere.radius;
            if (glm::length(body->velocity) < settings.sleepSpeed && surfaceSpin < settings.sleepSpeed) {
                body->restingTime += dt;
                if (body->restingTime >= settings.sleepDelay) {
                    body->asleep = true;
                    body->velocity = Vec3(0.0f);
                    body->angularVelocity = Vec3(0.0f);
                }
            } else {
                body->restingTime = 0.0f;
            }
        }
    }

    // Write the poses back; spheres turn by their spin.
    for (const Sphere& sphere : spheres) {
        if (sphere.body == nullptr || sphere.body->asleep) {
            continue;
        }
        Transform& transform = *sphere.transform;
        transform.position = sphere.center;
        const Vec3& spin = sphere.body->angularVelocity;
        if (const f32 rate = glm::length(spin); rate > 1e-6f) {
            transform.rotation = glm::normalize(glm::angleAxis(rate * dt, spin / rate) * transform.rotation);
        }
    }

    // Distance constraints (rods, ropes, and damped springs).
    if (const auto* constraintPool = world.storage<DistanceConstraint>();
        constraintPool != nullptr && constraintPool->size() > 0 && dt > 0.0f) {
        world.view<Transform, RigidBody, const DistanceConstraint>().each(
            [&](ecs::Entity entityA, Transform& transformA, RigidBody& bodyA, const DistanceConstraint& c) {
                if (!std::isfinite(c.restLength) || c.restLength < 0.0f || bodyA.mass <= 0.0f) {
                    return;
                }
                const bool hasTarget = c.target.valid() && world.alive(c.target) && c.target != entityA;
                Transform* transformB = hasTarget ? world.tryGet<Transform>(c.target) : nullptr;
                RigidBody* bodyB = (transformB != nullptr) ? world.tryGet<RigidBody>(c.target) : nullptr;
                if (hasTarget && transformB == nullptr) {
                    return;
                }
                const Vec3 posB = transformB != nullptr ? transformB->position : c.worldAnchor;
                const Vec3 delta = posB - transformA.position;
                const f32 dist = glm::length(delta);
                if (dist <= 1e-6f) {
                    return;
                }
                const f32 error = dist - c.restLength;
                if (c.ropeOnly && error <= 0.0f) {
                    return;
                }
                const Vec3 dir = delta / dist;
                const f32 invMassA = 1.0f / bodyA.mass;
                const f32 invMassB = (bodyB != nullptr && bodyB->mass > 0.0f) ? (1.0f / bodyB->mass) : 0.0f;
                const f32 invMassSum = invMassA + invMassB;
                if (invMassSum <= 0.0f) {
                    return;
                }
                if (std::abs(error) > 1e-4f) {
                    wake(bodyA);
                    if (bodyB != nullptr) {
                        wake(*bodyB);
                    }
                }
                const Vec3 velB = bodyB != nullptr ? bodyB->velocity : Vec3(0.0f);
                const f32 relVel = glm::dot(velB - bodyA.velocity, dir);

                if (c.stiffness > 0.0f) {
                    // Soft spring-damper force (Hooke's law + viscous damping).
                    const f32 force = c.stiffness * error + std::max(c.damping, 0.0f) * relVel;
                    const Vec3 impulse = dir * (force * dt);
                    bodyA.velocity += impulse * invMassA;
                    if (bodyB != nullptr) {
                        bodyB->velocity -= impulse * invMassB;
                    }
                } else {
                    // Rigid rod/rope: positional projection + velocity impulse along constraint axis.
                    const f32 correction = error / invMassSum;
                    transformA.position += dir * (correction * invMassA);
                    if (bodyB != nullptr && transformB != nullptr) {
                        transformB->position -= dir * (correction * invMassB);
                    }
                    const f32 dampingRatio = std::clamp(c.damping, 0.0f, 1.0f);
                    const f32 velImpulse = (relVel + (error / dt) * 0.1f * (1.0f - dampingRatio)) / invMassSum;
                    if (!c.ropeOnly || relVel > 0.0f) {
                        bodyA.velocity += dir * (velImpulse * invMassA);
                        if (bodyB != nullptr) {
                            bodyB->velocity -= dir * (velImpulse * invMassB);
                        }
                    }
                }
            });
    }
}

std::optional<RayHit> raycast(const ecs::World& world, const Vec3& origin, const Vec3& direction,
                              f32 maxDistance, u32 layerMask) {
    const auto* filters = world.storage<CollisionFilter>();
    std::optional<RayHit> nearest;
    const auto consider = [&](ecs::Entity entity, f32 distance, const Vec3& normal) {
        // Ties go to the lowest entity index, whatever order colliders are visited in.
        if (distance <= maxDistance &&
            (!nearest || distance < nearest->distance ||
             (distance == nearest->distance && entity.index < nearest->entity.index))) {
            nearest = RayHit{entity, distance, origin + direction * distance, normal};
        }
    };

    world.view<const SphereCollider, const Transform>().each(
        [&](ecs::Entity entity, const SphereCollider& sphere, const Transform& transform) {
            if ((filterOf(filters, entity.index).layer & layerMask) == 0u) {
                return;
            }
            const f32 radius = sphere.radius * largestScale(transform);
            if (!finite(transform.position) || !std::isfinite(radius)) {
                return;  // as in step(): broken colliders are left out
            }
            const Vec3 toCenter = transform.position - origin;
            const f32 along = glm::dot(toCenter, direction);
            const f32 missSquared = glm::dot(toCenter, toCenter) - along * along;
            if (glm::dot(toCenter, toCenter) <= radius * radius) {
                consider(entity, 0.0f, -direction);  // starts inside
                return;
            }
            if (along < 0.0f || missSquared > radius * radius) {
                return;
            }
            const f32 distance = along - std::sqrt(radius * radius - missSquared);
            const Vec3 point = origin + direction * distance;
            consider(entity, distance, glm::normalize(point - transform.position));
        });

    world.view<const BoxCollider, const Transform>().each(
        [&](ecs::Entity entity, const BoxCollider& collider, const Transform& transform) {
            if ((filterOf(filters, entity.index).layer & layerMask) == 0u) {
                return;
            }
            const Box box = makeBox(entity, transform, collider);
            if (!finite(box.boundsMin) || !finite(box.boundsMax)) {
                return;  // NaN fails every slab comparison: it would be hit at distance 0
            }
            if (const auto hit = rayBox(box, origin, direction, maxDistance)) {
                consider(entity, hit->distance, hit->normal);
            }
        });

    world.view<const CapsuleCollider, const Transform>().each(
        [&](ecs::Entity entity, const CapsuleCollider& capsule, const Transform& transform) {
            if ((filterOf(filters, entity.index).layer & layerMask) == 0u) {
                return;
            }
            const f32 scaleXZ = std::max(std::abs(transform.scale.x), std::abs(transform.scale.z));
            const f32 radius = capsule.radius * scaleXZ;
            const f32 halfHeight = capsule.halfHeight * std::abs(transform.scale.y);
            if (const auto hit = rayCapsule(origin, direction, maxDistance, transform.position, radius, halfHeight)) {
                consider(entity, hit->first, hit->second);
            }
        });
    return nearest;
}

std::optional<RayHit> sphereCast(const ecs::World& world, const Vec3& origin, f32 radius,
                                 const Vec3& direction, f32 maxDistance, u32 layerMask) {
    if (!finite(origin) || !finite(direction) || !std::isfinite(radius) || !std::isfinite(maxDistance) ||
        radius < 0.0f || maxDistance < 0.0f) {
        return std::nullopt;
    }
    if (radius <= 1e-6f) {
        return raycast(world, origin, direction, maxDistance, layerMask);
    }
    const f32 dirLen = glm::length(direction);
    if (dirLen < 1e-6f) {
        return std::nullopt;
    }
    const Vec3 dir = direction / dirLen;

    const auto* filters = world.storage<CollisionFilter>();
    std::optional<RayHit> nearest;
    const auto consider = [&](ecs::Entity entity, f32 distance, const Vec3& normal) {
        if (distance < 0.0f || distance > maxDistance) {
            return;
        }
        if (!nearest || distance < nearest->distance ||
            (distance == nearest->distance && entity.index < nearest->entity.index)) {
            const Vec3 centerAtHit = origin + dir * distance;
            const Vec3 contactPoint = centerAtHit - normal * radius;
            nearest = RayHit{entity, distance, contactPoint, normal};
        }
    };

    world.view<const SphereCollider, const Transform>().exclude<Trigger>().each(
        [&](ecs::Entity entity, const SphereCollider& sphere, const Transform& transform) {
            if ((filterOf(filters, entity.index).layer & layerMask) == 0u) {
                return;
            }
            const f32 r = sphere.radius * largestScale(transform) + radius;
            if (!finite(transform.position) || !std::isfinite(r) || r <= 0.0f) {
                return;
            }
            const Vec3 toCenter = transform.position - origin;
            const f32 along = glm::dot(toCenter, dir);
            const f32 distSq = glm::dot(toCenter, toCenter);
            if (distSq <= r * r) {
                const Vec3 n = distSq > 1e-8f ? glm::normalize(origin - transform.position) : -dir;
                consider(entity, 0.0f, n);
                return;
            }
            if (along < 0.0f) {
                return;
            }
            const f32 missSq = distSq - along * along;
            if (missSq > r * r) {
                return;
            }
            const f32 dist = along - std::sqrt(r * r - missSq);
            const Vec3 centerAtHit = origin + dir * dist;
            consider(entity, dist, glm::normalize(centerAtHit - transform.position));
        });

    world.view<const BoxCollider, const Transform>().exclude<Trigger>().each(
        [&](ecs::Entity entity, const BoxCollider& collider, const Transform& transform) {
            if ((filterOf(filters, entity.index).layer & layerMask) == 0u) {
                return;
            }
            Box inflated = makeBox(entity, transform, collider);
            if (!finite(inflated.boundsMin) || !finite(inflated.boundsMax)) {
                return;
            }
            inflated.half += Vec3(radius);
            if (const auto hit = rayBox(inflated, origin, dir, maxDistance)) {
                consider(entity, hit->distance, hit->normal);
            }
        });

    world.view<const CapsuleCollider, const Transform>().exclude<Trigger>().each(
        [&](ecs::Entity entity, const CapsuleCollider& capsule, const Transform& transform) {
            if ((filterOf(filters, entity.index).layer & layerMask) == 0u) {
                return;
            }
            const f32 scaleXZ = std::max(std::abs(transform.scale.x), std::abs(transform.scale.z));
            const f32 r = capsule.radius * scaleXZ + radius;
            const f32 h = capsule.halfHeight * std::abs(transform.scale.y);
            if (const auto hit = rayCapsule(origin, dir, maxDistance, transform.position, r, h)) {
                consider(entity, hit->first, hit->second);
            }
        });
    return nearest;
}

std::vector<ecs::Entity> overlapSphere(const ecs::World& world, const Vec3& center, f32 radius,
                                       u32 layerMask) {
    std::vector<ecs::Entity> hits;
    if (!finite(center) || !std::isfinite(radius) || radius < 0.0f) {
        return hits;
    }
    const auto* filters = world.storage<CollisionFilter>();
    world.view<const SphereCollider, const Transform>().each(
        [&](ecs::Entity entity, const SphereCollider& sphere, const Transform& transform) {
            if ((filterOf(filters, entity.index).layer & layerMask) == 0u) {
                return;
            }
            const f32 r = sphere.radius * largestScale(transform);
            if (!finite(transform.position) || !std::isfinite(r) || r < 0.0f) {
                return;
            }
            const Vec3 delta = transform.position - center;
            const f32 reach = radius + r;
            if (glm::dot(delta, delta) <= reach * reach) {
                hits.push_back(entity);
            }
        });
    world.view<const BoxCollider, const Transform>().each(
        [&](ecs::Entity entity, const BoxCollider& collider, const Transform& transform) {
            if ((filterOf(filters, entity.index).layer & layerMask) == 0u) {
                return;
            }
            const Box box = makeBox(entity, transform, collider);
            if (!finite(box.boundsMin) || !finite(box.boundsMax)) {
                return;
            }
            if (sphereBoxContact(box, center, radius).has_value()) {
                hits.push_back(entity);
            }
        });
    world.view<const CapsuleCollider, const Transform>().each(
        [&](ecs::Entity entity, const CapsuleCollider& capsule, const Transform& transform) {
            if ((filterOf(filters, entity.index).layer & layerMask) == 0u) {
                return;
            }
            const f32 scaleXZ = std::max(std::abs(transform.scale.x), std::abs(transform.scale.z));
            const f32 r = capsule.radius * scaleXZ;
            const f32 h = std::max(capsule.halfHeight * std::abs(transform.scale.y), 0.0f);
            if (!finite(transform.position) || !std::isfinite(r) || !std::isfinite(h) || r < 0.0f) {
                return;
            }
            const Vec3 closest(transform.position.x,
                               std::clamp(center.y, transform.position.y - h, transform.position.y + h),
                               transform.position.z);
            const Vec3 delta = closest - center;
            const f32 reach = radius + r;
            if (glm::dot(delta, delta) <= reach * reach) {
                hits.push_back(entity);
            }
        });
    std::sort(hits.begin(), hits.end(),
              [](ecs::Entity a, ecs::Entity b) { return a.index < b.index; });
    hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
    return hits;
}

void SpatialIndex::clear() {
    bvh_.clear();
    proxies_.clear();
}

void SpatialIndex::sync(const ecs::World& world) {
    struct Entry {
        ecs::Entity entity;
        scene::Aabb bounds;
    };
    std::unordered_map<u32, Entry> current;
    const auto mergeBounds = [&](ecs::Entity entity, const scene::Aabb& box) {
        if (!finite(box.min) || !finite(box.max)) {
            return;
        }
        const auto [it, inserted] = current.emplace(entity.index, Entry{entity, box});
        if (!inserted) {
            it->second.bounds.min = glm::min(it->second.bounds.min, box.min);
            it->second.bounds.max = glm::max(it->second.bounds.max, box.max);
        }
    };

    world.view<const SphereCollider, const Transform>().each(
        [&](ecs::Entity entity, const SphereCollider& sphere, const Transform& transform) {
            const f32 r = sphere.radius * largestScale(transform);
            if (finite(transform.position) && std::isfinite(r) && r >= 0.0f) {
                mergeBounds(entity, {transform.position - Vec3(r), transform.position + Vec3(r)});
            }
        });
    world.view<const BoxCollider, const Transform>().each(
        [&](ecs::Entity entity, const BoxCollider& collider, const Transform& transform) {
            const Box box = makeBox(entity, transform, collider);
            mergeBounds(entity, {box.boundsMin, box.boundsMax});
        });
    world.view<const CapsuleCollider, const Transform>().each(
        [&](ecs::Entity entity, const CapsuleCollider& capsule, const Transform& transform) {
            const f32 scaleXZ = std::max(std::abs(transform.scale.x), std::abs(transform.scale.z));
            const f32 r = capsule.radius * scaleXZ;
            const f32 h = std::max(capsule.halfHeight * std::abs(transform.scale.y), 0.0f);
            if (finite(transform.position) && std::isfinite(r) && std::isfinite(h) && r >= 0.0f) {
                const Vec3 ext(r, r + h, r);
                mergeBounds(entity, {transform.position - ext, transform.position + ext});
            }
        });

    // Remove proxies for destroyed, recycled, or collider-less entities.
    for (auto it = proxies_.begin(); it != proxies_.end();) {
        const auto cur = current.find(it->first);
        if (cur == current.end() || bvh_.entityOf(it->second) != cur->second.entity) {
            bvh_.remove(it->second);
            it = proxies_.erase(it);
        } else {
            ++it;
        }
    }

    // Insert or incrementally update moved proxies.
    for (const auto& [slot, entry] : current) {
        if (const auto it = proxies_.find(slot); it != proxies_.end()) {
            bvh_.update(it->second, entry.bounds);
        } else {
            proxies_.emplace(slot, bvh_.insert(entry.entity, entry.bounds));
        }
    }
}

std::optional<RayHit> SpatialIndex::raycast(const ecs::World& world, const Vec3& origin,
                                            const Vec3& direction, f32 maxDistance,
                                            u32 layerMask) const {
    const auto* filters = world.storage<CollisionFilter>();
    const auto* transforms = world.storage<Transform>();
    const auto* spheres = world.storage<SphereCollider>();
    const auto* boxes = world.storage<BoxCollider>();
    const auto* capsules = world.storage<CapsuleCollider>();
    if (transforms == nullptr) {
        return std::nullopt;
    }

    std::optional<RayHit> nearest;
    const auto consider = [&](ecs::Entity entity, f32 distance, const Vec3& normal) {
        if (distance <= maxDistance &&
            (!nearest || distance < nearest->distance ||
             (distance == nearest->distance && entity.index < nearest->entity.index))) {
            nearest = RayHit{entity, distance, origin + direction * distance, normal};
        }
    };

    bvh_.raycast(origin, direction, maxDistance,
                 [&](scene::DynamicBvh::ProxyId, ecs::Entity entity, f32) -> f32 {
                     const f32 currentMax = nearest ? nearest->distance : maxDistance;
                     if (!world.alive(entity) || (filterOf(filters, entity.index).layer & layerMask) == 0u) {
                         return currentMax;
                     }
                     const u32 slot = entity.index;
                     const Transform* transform = transforms->tryGet(slot);
                     if (transform == nullptr) {
                         return currentMax;
                     }
                     if (spheres != nullptr) {
                         if (const SphereCollider* sphere = spheres->tryGet(slot)) {
                             const f32 radius = sphere->radius * largestScale(*transform);
                             if (finite(transform->position) && std::isfinite(radius)) {
                                 const Vec3 toCenter = transform->position - origin;
                                 const f32 along = glm::dot(toCenter, direction);
                                 const f32 missSq = glm::dot(toCenter, toCenter) - along * along;
                                 if (glm::dot(toCenter, toCenter) <= radius * radius) {
                                     consider(entity, 0.0f, -direction);
                                 } else if (along >= 0.0f && missSq <= radius * radius) {
                                     const f32 d = along - std::sqrt(radius * radius - missSq);
                                     consider(entity, d, glm::normalize(origin + direction * d - transform->position));
                                 }
                             }
                         }
                     }
                     if (boxes != nullptr) {
                         if (const BoxCollider* collider = boxes->tryGet(slot)) {
                             const Box box = makeBox(entity, *transform, *collider);
                             if (finite(box.boundsMin) && finite(box.boundsMax)) {
                                 if (const auto hit = rayBox(box, origin, direction, currentMax)) {
                                     consider(entity, hit->distance, hit->normal);
                                 }
                             }
                         }
                     }
                     if (capsules != nullptr) {
                         if (const CapsuleCollider* capsule = capsules->tryGet(slot)) {
                             const f32 scaleXZ =
                                 std::max(std::abs(transform->scale.x), std::abs(transform->scale.z));
                             const f32 radius = capsule->radius * scaleXZ;
                             const f32 halfHeight = capsule->halfHeight * std::abs(transform->scale.y);
                             if (const auto hit = rayCapsule(origin, direction, currentMax, transform->position,
                                                             radius, halfHeight)) {
                                 consider(entity, hit->first, hit->second);
                             }
                         }
                     }
                     return nearest ? nearest->distance : maxDistance;
                 });
    return nearest;
}

std::vector<ecs::Entity> SpatialIndex::overlapSphere(const ecs::World& world, const Vec3& center,
                                                     f32 radius, u32 layerMask) const {
    std::vector<ecs::Entity> hits;
    if (!finite(center) || !std::isfinite(radius) || radius < 0.0f) {
        return hits;
    }
    const auto* filters = world.storage<CollisionFilter>();
    const auto* transforms = world.storage<Transform>();
    const auto* spheres = world.storage<SphereCollider>();
    const auto* boxes = world.storage<BoxCollider>();
    const auto* capsules = world.storage<CapsuleCollider>();
    if (transforms == nullptr) {
        return hits;
    }

    bvh_.querySphere(center, radius, [&](scene::DynamicBvh::ProxyId, ecs::Entity entity) {
        if (!world.alive(entity) || (filterOf(filters, entity.index).layer & layerMask) == 0u) {
            return;
        }
        const u32 slot = entity.index;
        const Transform* transform = transforms->tryGet(slot);
        if (transform == nullptr) {
            return;
        }
        bool matched = false;
        if (spheres != nullptr) {
            if (const SphereCollider* sphere = spheres->tryGet(slot)) {
                const f32 r = sphere->radius * largestScale(*transform);
                const Vec3 d = transform->position - center;
                const f32 reach = radius + r;
                if (finite(transform->position) && std::isfinite(r) && r >= 0.0f &&
                    glm::dot(d, d) <= reach * reach) {
                    matched = true;
                }
            }
        }
        if (!matched && boxes != nullptr) {
            if (const BoxCollider* collider = boxes->tryGet(slot)) {
                const Box box = makeBox(entity, *transform, *collider);
                if (finite(box.boundsMin) && finite(box.boundsMax) &&
                    sphereBoxContact(box, center, radius).has_value()) {
                    matched = true;
                }
            }
        }
        if (!matched && capsules != nullptr) {
            if (const CapsuleCollider* capsule = capsules->tryGet(slot)) {
                const f32 scaleXZ = std::max(std::abs(transform->scale.x), std::abs(transform->scale.z));
                const f32 r = capsule->radius * scaleXZ;
                const f32 h = std::max(capsule->halfHeight * std::abs(transform->scale.y), 0.0f);
                const Vec3 closest(transform->position.x,
                                   std::clamp(center.y, transform->position.y - h, transform->position.y + h),
                                   transform->position.z);
                const Vec3 d = closest - center;
                const f32 reach = radius + r;
                if (finite(transform->position) && std::isfinite(r) && std::isfinite(h) && r >= 0.0f &&
                    glm::dot(d, d) <= reach * reach) {
                    matched = true;
                }
            }
        }
        if (matched) {
            hits.push_back(entity);
        }
    });
    std::sort(hits.begin(), hits.end(),
              [](ecs::Entity a, ecs::Entity b) { return a.index < b.index; });
    hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
    return hits;
}

MoveResult moveAndSlide(ecs::World& world, ecs::Entity entity, const Vec3& displacement,
                        const MoveSettings& settings) {
    MoveResult result;
    Transform* transform = world.tryGet<Transform>(entity);
    const SphereCollider* sphereBody = world.tryGet<SphereCollider>(entity);
    const CapsuleCollider* capsuleBody = world.tryGet<CapsuleCollider>(entity);
    if (transform == nullptr || (sphereBody == nullptr && capsuleBody == nullptr) ||
        !finite(transform->position) || !finite(displacement)) {
        return result;
    }

    f32 radius = 0.0f;
    f32 halfHeight = 0.0f;
    if (capsuleBody != nullptr) {
        const f32 scaleXZ = std::max(std::abs(transform->scale.x), std::abs(transform->scale.z));
        radius = capsuleBody->radius * scaleXZ;
        halfHeight = std::max(capsuleBody->halfHeight * std::abs(transform->scale.y), 0.0f);
    } else {
        radius = sphereBody->radius * largestScale(*transform);
    }
    if (!std::isfinite(radius) || !std::isfinite(halfHeight) || radius <= 0.0f) {
        return result;
    }
    const f32 walkable = std::cos(settings.maxSlope);

    // What the character can bump into: boxes, spheres, and other capsules (respecting CollisionFilter).
    const auto* kinematics = world.storage<Kinematic>();
    const auto* filters = world.storage<CollisionFilter>();
    const CollisionFilter myFilter = filterOf(filters, entity.index);

    std::vector<Box> boxes;
    world.view<const Transform, const BoxCollider>().exclude<Trigger>().each(
        [&](ecs::Entity other, const Transform& pose, const BoxCollider& collider) {
            if (other == entity || !filtersMatch(myFilter, filterOf(filters, other.index))) {
                return;
            }
            Box box = makeBox(other, pose, collider,
                              kinematics != nullptr ? kinematics->tryGet(other.index) : nullptr);
            if (finite(box.boundsMin) && finite(box.boundsMax)) {
                boxes.push_back(box);
            }
        });
    struct RoundObstacle {
        Vec3 center;
        f32 radius;
        f32 halfHeight;  ///< 0 for spheres, > 0 for vertical capsules.
    };
    std::vector<RoundObstacle> rounds;
    world.view<const Transform, const SphereCollider>().exclude<Trigger>().each(
        [&](ecs::Entity other, const Transform& pose, const SphereCollider& collider) {
            if (other == entity || !filtersMatch(myFilter, filterOf(filters, other.index))) {
                return;
            }
            const f32 otherR = collider.radius * largestScale(pose);
            if (finite(pose.position) && std::isfinite(otherR) && otherR > 0.0f) {
                rounds.push_back({pose.position, otherR, 0.0f});
            }
        });
    world.view<const Transform, const CapsuleCollider>().exclude<Trigger>().each(
        [&](ecs::Entity other, const Transform& pose, const CapsuleCollider& collider) {
            if (other == entity || !filtersMatch(myFilter, filterOf(filters, other.index))) {
                return;
            }
            const f32 scaleXZ = std::max(std::abs(pose.scale.x), std::abs(pose.scale.z));
            const f32 otherR = collider.radius * scaleXZ;
            const f32 otherH = std::max(collider.halfHeight * std::abs(pose.scale.y), 0.0f);
            if (finite(pose.position) && std::isfinite(otherR) && std::isfinite(otherH) && otherR > 0.0f) {
                rounds.push_back({pose.position, otherR, otherH});
            }
        });

    const auto shapeBoxContact = [&](const Box& box, const Vec3& pos, f32 r) {
        return capsuleBoxContact(box, pos, r, halfHeight);
    };
    const auto shapeRoundContact = [&](const RoundObstacle& obs, const Vec3& pos, f32 r)
        -> std::optional<Penetration> {
        // Closest vertical pair between [pos.y - halfHeight, pos.y + halfHeight] and
        // [obs.center.y - obs.halfHeight, obs.center.y + obs.halfHeight].
        const f32 aMin = pos.y - halfHeight;
        const f32 aMax = pos.y + halfHeight;
        const f32 bMin = obs.center.y - obs.halfHeight;
        const f32 bMax = obs.center.y + obs.halfHeight;
        f32 yA = pos.y;
        f32 yB = obs.center.y;
        if (aMax < bMin) {
            yA = aMax;
            yB = bMin;
        } else if (bMax < aMin) {
            yA = aMin;
            yB = bMax;
        } else {
            const f32 mid = 0.5f * (std::max(aMin, bMin) + std::min(aMax, bMax));
            yA = mid;
            yB = mid;
        }
        const Vec3 diff = Vec3(obs.center.x, yB, obs.center.z) - Vec3(pos.x, yA, pos.z);
        const f32 dist = glm::length(diff);
        const f32 reach = r + obs.radius;
        if (dist >= reach) {
            return std::nullopt;
        }
        const Vec3 normal = dist > 1e-6f ? diff / dist : Vec3(0.0f, 1.0f, 0.0f);
        return Penetration{normal, reach - dist};
    };

    // Runs the core iterative sweep-and-slide from `startPos` by `moveDelta`.
    const auto runSlide = [&](Vec3 position, const Vec3& moveDelta, u32 maxIters,
                              bool& hitWallOut) -> std::pair<Vec3, MoveResult> {
        MoveResult local;
        const Vec3 start = position;
        hitWallOut = false;
        const auto touch = [&](const Vec3& normal, const Vec3& surfaceVelocity) {
            if (normal.y >= walkable) {
                local.grounded = true;
                local.groundNormal = normal;
                local.groundVelocity = surfaceVelocity;
            } else {
                hitWallOut = true;
            }
        };

        // Depenetrate any existing overlap.
        for (const Box& box : boxes) {
            if (const auto contact = shapeBoxContact(box, position, radius)) {
                position -= contact->normal * (contact->depth + settings.skin);
                touch(-contact->normal, box.velocityAt(position));
            }
        }
        for (const RoundObstacle& obs : rounds) {
            if (const auto contact = shapeRoundContact(obs, position, radius)) {
                position -= contact->normal * (contact->depth + settings.skin);
                touch(-contact->normal, Vec3(0.0f));
            }
        }

        Vec3 remaining = moveDelta;
        for (u32 iteration = 0; iteration < maxIters; ++iteration) {
            const f32 length = glm::length(remaining);
            if (length < 1e-6f) {
                break;
            }
            const Vec3 direction = remaining / length;
            f32 nearest = length;
            Vec3 normal(0.0f);
            Vec3 surfaceVelocity(0.0f);

            if (halfHeight <= 1e-5f) {
                // Fast exact ray-vs-inflated-box path for spheres.
                for (const Box& box : boxes) {
                    const auto hit = rayBox(box, position, direction, nearest, radius);
                    if (!hit || hit->distance >= nearest) {
                        continue;
                    }
                    const auto contact =
                        sphereBoxContact(box, position + direction * hit->distance, radius + 2.0f * settings.skin);
                    if (contact && glm::dot(direction, contact->normal) > 0.0f) {
                        nearest = hit->distance;
                        normal = -contact->normal;
                        surfaceVelocity = box.velocityAt(position + direction * hit->distance);
                    }
                }
            } else {
                // Swept capsule vs OBB: AABB reject + sub-stepped binary search for exact TOI.
                const Vec3 sweepMin = glm::min(position, position + direction * nearest) -
                                      Vec3(radius, radius + halfHeight, radius);
                const Vec3 sweepMax = glm::max(position, position + direction * nearest) +
                                      Vec3(radius, radius + halfHeight, radius);
                for (const Box& box : boxes) {
                    if (box.boundsMax.x < sweepMin.x || box.boundsMin.x > sweepMax.x ||
                        box.boundsMax.y < sweepMin.y || box.boundsMin.y > sweepMax.y ||
                        box.boundsMax.z < sweepMin.z || box.boundsMin.z > sweepMax.z) {
                        continue;
                    }
                    const u32 steps = std::clamp<u32>(
                        static_cast<u32>(std::ceil(nearest / std::max(radius * 0.45f, 0.05f))), 1u, 32u);
                    f32 prevT = 0.0f;
                    for (u32 s = 1; s <= steps; ++s) {
                        const f32 curT = nearest * (static_cast<f32>(s) / static_cast<f32>(steps));
                        const auto hit = shapeBoxContact(box, position + direction * curT, radius);
                        if (hit && glm::dot(direction, hit->normal) > 0.0f) {
                            f32 lo = prevT;
                            f32 hi = curT;
                            Penetration refined = *hit;
                            for (int b = 0; b < 10; ++b) {
                                const f32 mid = 0.5f * (lo + hi);
                                if (const auto midHit = shapeBoxContact(box, position + direction * mid, radius)) {
                                    hi = mid;
                                    refined = *midHit;
                                } else {
                                    lo = mid;
                                }
                            }
                            if (lo < nearest) {
                                nearest = lo;
                                normal = -refined.normal;
                                surfaceVelocity = box.velocityAt(position + direction * lo);
                            }
                            break;
                        }
                        prevT = curT;
                    }
                }
            }

            // Round obstacles (spheres and other capsules): exact analytical ray-vs-Minkowski-capsule.
            for (const RoundObstacle& obs : rounds) {
                const f32 combinedR = radius + obs.radius;
                const f32 combinedH = halfHeight + obs.halfHeight;
                if (const auto hit = rayCapsule(position, direction, nearest, obs.center, combinedR, combinedH)) {
                    if (hit->first < nearest && glm::dot(direction, hit->second) < 0.0f) {
                        nearest = hit->first;
                        normal = hit->second;
                        surfaceVelocity = Vec3(0.0f);
                    }
                }
            }

            if (normal == Vec3(0.0f)) {
                position += remaining;
                break;
            }
            local.blocked = true;
            touch(normal, surfaceVelocity);
            position += direction * nearest + normal * settings.skin;
            Vec3 slideNormal = normal;
            if (normal.y < walkable && remaining.y >= 0.0f) {
                const Vec3 flat(normal.x, 0.0f, normal.z);
                if (glm::length(flat) > 1e-4f) {
                    slideNormal = glm::normalize(flat);
                }
            }
            remaining = direction * (length - nearest);
            remaining -= slideNormal * glm::dot(remaining, slideNormal);
        }

        local.moved = position - start;
        return {position, local};
    };

    const Vec3 startPos = transform->position;
    bool hitWall = false;
    auto [finalPos, finalResult] = runSlide(startPos, displacement, settings.iterations, hitWall);

    // UE5-style stair step-up: when horizontal motion was blocked by a vertical face,
    // test stepping up by `stepHeight`, advancing horizontally, and settling vertically
    // (single-iteration settle so the capsule never slides sideways off the step edge).
    const Vec3 horizDisp(displacement.x, 0.0f, displacement.z);
    const f32 horizLenSq = glm::dot(horizDisp, horizDisp);
    if (settings.stepHeight > 1e-4f && hitWall && horizLenSq > 1e-8f) {
        bool dummyWall = false;
        const auto [upPos, upRes] = runSlide(startPos, Vec3(0.0f, settings.stepHeight, 0.0f), 1u, dummyWall);
        const f32 steppedUp = upPos.y - startPos.y;
        if (steppedUp > 1e-4f) {
            const auto [fwdPos, fwdRes] = runSlide(upPos, horizDisp, settings.iterations, dummyWall);
            const f32 dropDist = steppedUp + std::max(-displacement.y, 0.0f) + settings.skin * 2.0f;
            const auto [downPos, downRes] = runSlide(fwdPos, Vec3(0.0f, -dropDist, 0.0f), 1u, dummyWall);
            const Vec2 normalHoriz(finalPos.x - startPos.x, finalPos.z - startPos.z);
            const Vec2 stepHoriz(downPos.x - startPos.x, downPos.z - startPos.z);
            const bool landedOnStep = downRes.grounded || (downRes.blocked && downPos.y > startPos.y + 1e-3f);
            if (landedOnStep && glm::dot(stepHoriz, stepHoriz) > glm::dot(normalHoriz, normalHoriz) + 1e-4f) {
                finalPos = downPos;
                finalResult = downRes;
                finalResult.moved = finalPos - startPos;
                finalResult.blocked = fwdRes.blocked;
            }
        }
    }

    transform->position = finalPos;
    return finalResult;
}

void interpolate(ecs::World& world, f32 alpha) {
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    world.view<const RigidBody, const Transform, scene::WorldTransform>().each(
        [alpha](const RigidBody& body, const Transform& transform, scene::WorldTransform& drawn) {
            if (body.hasPrevious) {
                Transform blended = transform;
                blended.position = glm::mix(body.previousPosition, transform.position, alpha);
                blended.rotation = glm::slerp(body.previousRotation, transform.rotation, alpha);
                drawn.matrix = blended.localMatrix();
            }
        });
}

void updateSpringArms(ecs::World& world, f32 dt, const SpatialIndex* spatialIndex) {
    const auto cast = [&](const Vec3& origin, const Vec3& dir, f32 maxDist, u32 mask) {
        return spatialIndex != nullptr ? spatialIndex->raycast(world, origin, dir, maxDist, mask)
                                       : raycast(world, origin, dir, maxDist, mask);
    };

    world.view<SpringArm, Transform>().each([&](ecs::Entity armEntity, SpringArm& arm, Transform& armT) {
        Vec3 targetPos{0.0f};
        if (arm.target.valid() && world.alive(arm.target)) {
            if (const auto* targetWT = world.tryGet<scene::WorldTransform>(arm.target)) {
                targetPos = Vec3(targetWT->matrix[3]);
            } else if (const auto* targetT = world.tryGet<Transform>(arm.target)) {
                targetPos = targetT->position;
            }
        }

        const Vec3 desiredPivot = targetPos + arm.targetOffset;
        const f32 desiredLen = std::max(arm.targetArmLength, 0.0f);
        if (!arm.initialized || arm.lagSpeed <= 0.0f || dt <= 0.0f) {
            arm.smoothedPivot = desiredPivot;
            arm.currentArmLength = desiredLen;
            arm.initialized = true;
        } else {
            const f32 alpha = 1.0f - std::exp(-arm.lagSpeed * dt);
            arm.smoothedPivot = glm::mix(arm.smoothedPivot, desiredPivot, alpha);
        }

        const Quat rot =
            glm::angleAxis(arm.yaw, Vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(arm.pitch, Vec3(1.0f, 0.0f, 0.0f));
        const Vec3 armDir = glm::normalize(rot * Vec3(0.0f, 0.0f, 1.0f));

        f32 resolvedLen = desiredLen;
        if (arm.doCollisionTest && desiredLen > 1e-4f) {
            Vec3 rayOrigin = arm.smoothedPivot;
            f32 traveled = 0.0f;
            for (int hop = 0; hop < 3; ++hop) {
                const f32 remaining = desiredLen - traveled;
                if (remaining <= 1e-4f) {
                    break;
                }
                const auto hit = cast(rayOrigin, armDir, remaining, arm.collisionMask);
                if (!hit.has_value()) {
                    break;
                }
                if (hit->entity == arm.target || hit->entity == armEntity) {
                    const f32 advance = hit->distance + 0.02f;
                    traveled += advance;
                    rayOrigin = arm.smoothedPivot + armDir * traveled;
                    continue;
                }
                resolvedLen = std::max(0.0f, traveled + hit->distance - std::max(arm.probeRadius, 0.0f));
                break;
            }
        }

        // Pull in immediately on obstruction so the camera never clips through walls;
        // smoothly extend back out when the obstruction clears.
        if (resolvedLen < arm.currentArmLength || arm.lagSpeed <= 0.0f || dt <= 0.0f) {
            arm.currentArmLength = resolvedLen;
        } else {
            const f32 alpha = 1.0f - std::exp(-arm.lagSpeed * dt);
            arm.currentArmLength = arm.currentArmLength + (resolvedLen - arm.currentArmLength) * alpha;
        }

        armT.position = arm.smoothedPivot + armDir * arm.currentArmLength + rot * arm.socketOffset;
        armT.rotation = rot;
    });
}

void addComponentSerializers(scene::ComponentSerializers& serializers) {
    using scene::EntityRefs;
    using scene::Fields;
    using scene::formatField;
    using scene::parseField;
    serializers.add<RigidBody>(
        "RigidBody",
        [](const RigidBody& body, Fields& out, const EntityRefs&) {
            out["velocity"] = formatField(body.velocity);
            out["angular_velocity"] = formatField(body.angularVelocity);
            out["mass"] = formatField(body.mass);
            out["restitution"] = formatField(body.restitution);
            out["friction"] = formatField(body.friction);
            out["gravity_scale"] = formatField(body.gravityScale);
            out["linear_damping"] = formatField(body.linearDamping);
            out["angular_damping"] = formatField(body.angularDamping);
        },
        [](RigidBody& body, const Fields& in, const EntityRefs&) -> Result<> {
            for (auto parsed : {parseField(in, "velocity", body.velocity),
                                parseField(in, "angular_velocity", body.angularVelocity),
                                parseField(in, "mass", body.mass),
                                parseField(in, "restitution", body.restitution),
                                parseField(in, "friction", body.friction),
                                parseField(in, "gravity_scale", body.gravityScale),
                                parseField(in, "linear_damping", body.linearDamping),
                                parseField(in, "angular_damping", body.angularDamping)}) {
                if (!parsed) {
                    return parsed;
                }
            }
            return {};
        });
    serializers.add<SphereCollider>(
        "SphereCollider",
        [](const SphereCollider& sphere, Fields& out, const EntityRefs&) { out["radius"] = formatField(sphere.radius); },
        [](SphereCollider& sphere, const Fields& in, const EntityRefs&) { return parseField(in, "radius", sphere.radius); });
    // Its velocity is derived each step: only the marker is saved.
    serializers.add<Kinematic>(
        "Kinematic", [](const Kinematic&, Fields&, const EntityRefs&) {},
        [](Kinematic&, const Fields&, const EntityRefs&) -> Result<> { return {}; });
    // Who is inside is runtime state: a loaded trigger starts empty.
    serializers.add<Trigger>(
        "Trigger", [](const Trigger&, Fields&, const EntityRefs&) {},
        [](Trigger&, const Fields&, const EntityRefs&) -> Result<> { return {}; });
    serializers.add<BoxCollider>(
        "BoxCollider",
        [](const BoxCollider& box, Fields& out, const EntityRefs&) { out["half_extents"] = formatField(box.halfExtents); },
        [](BoxCollider& box, const Fields& in, const EntityRefs&) { return parseField(in, "half_extents", box.halfExtents); });
    serializers.add<CapsuleCollider>(
        "CapsuleCollider",
        [](const CapsuleCollider& capsule, Fields& out, const EntityRefs&) {
            out["radius"] = formatField(capsule.radius);
            out["half_height"] = formatField(capsule.halfHeight);
        },
        [](CapsuleCollider& capsule, const Fields& in, const EntityRefs&) -> Result<> {
            for (auto parsed : {parseField(in, "radius", capsule.radius),
                                parseField(in, "half_height", capsule.halfHeight)}) {
                if (!parsed) {
                    return parsed;
                }
            }
            return {};
        });
    serializers.add<CollisionFilter>(
        "CollisionFilter",
        [](const CollisionFilter& filter, Fields& out, const EntityRefs&) {
            out["layer"] = formatField(filter.layer);
            out["mask"] = formatField(filter.mask);
        },
        [](CollisionFilter& filter, const Fields& in, const EntityRefs&) -> Result<> {
            for (auto parsed : {parseField(in, "layer", filter.layer), parseField(in, "mask", filter.mask)}) {
                if (!parsed) {
                    return parsed;
                }
            }
            return {};
        });
    serializers.add<DistanceConstraint>(
        "DistanceConstraint",
        [](const DistanceConstraint& c, Fields& out, const EntityRefs& refs) {
            if (const std::string id = refs.save(c.target); !id.empty()) {
                out["target"] = id;
            }
            out["world_anchor"] = formatField(c.worldAnchor);
            out["rest_length"] = formatField(c.restLength);
            out["stiffness"] = formatField(c.stiffness);
            out["damping"] = formatField(c.damping);
            out["rope_only"] = formatField(c.ropeOnly);
        },
        [](DistanceConstraint& c, const Fields& in, const EntityRefs& refs) -> Result<> {
            if (const auto it = in.find("target"); it != in.end() && !it->second.empty()) {
                c.target = refs.load(it->second);
                if (!c.target.valid()) {
                    return fail("unknown target entity '{}'", it->second);
                }
            }
            for (auto parsed : {parseField(in, "world_anchor", c.worldAnchor),
                                parseField(in, "rest_length", c.restLength),
                                parseField(in, "stiffness", c.stiffness),
                                parseField(in, "damping", c.damping),
                                parseField(in, "rope_only", c.ropeOnly)}) {
                if (!parsed) {
                    return parsed;
                }
            }
            return {};
        });
}

}  // namespace phi::physics
