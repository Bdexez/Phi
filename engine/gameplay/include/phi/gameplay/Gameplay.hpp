#pragma once

#include <phi/core/Math.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/Serialization.hpp>

#include <string>
#include <vector>

namespace phi::gameplay {

/// Ready-made behaviors a level gets from components alone, without
/// writing code: added in the editor's Details panel, saved with the level.

/// Turns the entity about `axis` (in its parent's space), as UE5's
/// RotatingMovementComponent does.
struct Rotator {
    Vec3 axis{0.0f, 1.0f, 0.0f};
    f32 speed = 1.0f;  ///< Radians per second of game time.
};

/// Picked up when the player comes within `radius` meters of it: the
/// entity, and what is attached below it, is removed and a Collected
/// event says so.
struct Collectible {
    f32 radius = 1.0f;
    u32 points = 1;
};

/// Who collects. Without any, the primary camera does (the player's view).
struct Player {};

/// Published on the EventBus when something was collected.
struct Collected {
    std::string name;
    u32 points = 0;
    usize remaining = 0;  ///< Collectibles left in the level.
};

void updateRotators(ecs::World& world, f32 delta);

/// How far the player's body reaches below their eyes.
inline constexpr f32 kPlayerHeight = 1.7f;

/// Collects what is within reach of the player, whose eyes are at `eyes`
/// (a world position) and whose body stands `height` below them: what is
/// within its radius of that upright segment, on the ground as well as at
/// eye level. Returns what was collected, in no particular order.
std::vector<Collected> updateCollectibles(ecs::World& world, const Vec3& eyes, f32 height = kPlayerHeight);

[[nodiscard]] usize collectibleCount(const ecs::World& world);

/// Rotator, Collectible and Player in scene files.
void addComponentSerializers(scene::ComponentSerializers& serializers);

}  // namespace phi::gameplay
