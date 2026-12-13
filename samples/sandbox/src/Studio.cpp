#include "Studio.hpp"

#include "LensEditor.hpp"

#include <phi/assets/Mesh.hpp>
#include <phi/physics/Physics.hpp>

namespace sandbox {

using namespace phi;

ecs::Entity buildStudio(scene::Scene& level, render::IRenderer& renderer, render::ResourceNames& names) {
    auto& world = level.world();
    const auto camera = level.createEntity("Camera");
    world.emplace<render::Camera>(camera);
    auto& eye = world.get<scene::Transform>(camera);
    eye.position = Vec3(0.0f, 1.5f, 4.0f);
    eye.rotation = glm::quatLookAt(glm::normalize(Vec3(0.0f, -0.25f, -1.0f)), Vec3(0.0f, 1.0f, 0.0f));
    world.emplace<render::DirectionalLight>(
        level.createEntity("Sun"), render::DirectionalLight{.direction = Vec3(0.0f, -1.0f, -0.2f),
                                                           .intensity = 0.2f,
                                                           .ambient = Vec3(0.05f),
                                                           .castShadows = false});

    renderer.setClearColor(Vec4(0.012f, 0.018f, 0.035f, 1.0f));
    const auto cube = renderer.createMesh(assets::makeCube(1.0f));
    const auto plane = renderer.createMesh(assets::makePlane(20.0f));
    names.name(cube, "studio/cube");
    names.name(plane, "studio/floor");
    const auto material = [&](const char* name, Vec3 base, Vec3 emission) {
        render::MaterialDesc desc;
        desc.baseColor = Vec4(base, 1.0f);
        desc.emissive = emission;
        desc.roughness = 0.15f;
        desc.specular = 0.0f;
        const auto handle = renderer.createMaterial(desc);
        names.name(handle, name);
        return handle;
    };
    const auto dark = material("studio/charcoal", Vec3(0.05f), Vec3(0.0f));
    const auto neon = material("studio/jade", Vec3(0.0f, 0.9f, 0.4f), Vec3(0.0f, 2.0f, 0.6f));
    const auto white = material("studio/porcelain", Vec3(1.0f), Vec3(1.0f, 0.85f, 0.65f));
    const auto floor = level.createEntity("Floor");
    world.emplace<render::MeshRenderer>(floor, plane, dark);
    world.emplace<physics::BoxCollider>(floor, Vec3(10.0f, 0.01f, 10.0f));
    const auto box = [&](const char* name, Vec3 at, Vec3 size, render::MaterialHandle surface) {
        const auto entity = level.createEntity(name);
        auto& transform = world.get<scene::Transform>(entity);
        transform.position = at;
        transform.scale = size;
        world.emplace<render::MeshRenderer>(entity, cube, surface);
    };
    box("Light panel", {0.0f, 1.5f, -2.0f}, {2.1f, 3.0f, 0.5f}, neon);
    // Markers at two depths, with the same apparent width. A red-channel
    // contrast measurement isolates them from the green reflection.
    for (int i = -2; i <= 2; ++i) {
        const float x = static_cast<float>(i) * 0.22f;
        box("Focus chart", {-1.375f + x, 0.85f, 0.0f}, {0.075f, 1.7f, 0.1f}, white);
        box("Far chart", {2.75f + x * 2.0f, 1.5f, -4.0f}, {0.15f, 3.0f, 0.2f}, white);
    }

    auto& settings = world.emplace<render::PostProcessVolume>(level.createEntity(LensEditor::kName)).settings;
    settings.toneMapper = render::ToneMapper::None;
    settings.bloomIntensity = 0.0f;
    settings.ssrIntensity = 0.65f;
    settings.ssrMaxDistance = 37.0f;
    settings.dofFocusDistance = 4.25f;
    settings.dofFocusRange = 0.75f;
    settings.dofMaxBlur = 9.0f;
    return camera;
}

}  // namespace sandbox
