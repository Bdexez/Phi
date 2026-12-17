#pragma once

#include "Spin.hpp"
#include "Roles.hpp"

#include <phi/animation/Animation.hpp>
#include <phi/audio/Components.hpp>
#include <phi/particles/Particles.hpp>
#include <phi/physics/Physics.hpp>
#include <phi/render/ResourceNames.hpp>
#include <phi/render/Serialization.hpp>

namespace sandbox {

inline phi::scene::ComponentSerializers studioSerializers(phi::animation::ClipNames& clips,
                                                           const phi::render::ResourceNames* names) {
    using namespace phi;
    auto registry = scene::ComponentSerializers::withSceneComponents();
    registry.requireKnownComponents();
    addIdentities(registry);
    render::addComponentSerializers(registry);
    physics::addComponentSerializers(registry);
    audio::addComponentSerializers(registry);
    particles::addComponentSerializers(registry);
    animation::addComponentSerializers(registry, clips);  // the lanterns sway on after a load
    registry.add<sandbox::Spin>(
        "Spin",
        [](const sandbox::Spin& spin, scene::Fields& out, const scene::EntityRefs&) {
            out["axis"] = scene::formatField(spin.axis);
            out["speed"] = scene::formatField(spin.speed);
        },
        [](sandbox::Spin& spin, const scene::Fields& in, const scene::EntityRefs&) -> Result<> {
            if (auto parsed = scene::parseField(in, "axis", spin.axis); !parsed) {
                return parsed;
            }
            return scene::parseField(in, "speed", spin.speed);
        });
    if (names) {
        render::addMeshRendererSerializer(registry, *names);  // by the names given at creation
    }
    return registry;
}

}  // namespace sandbox
