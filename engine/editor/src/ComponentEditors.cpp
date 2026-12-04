#include <phi/editor/ComponentEditors.hpp>

#include <phi/particles/Particles.hpp>
#include <phi/physics/Physics.hpp>
#include <phi/render/CameraShake.hpp>
#include <phi/render/Components.hpp>
#include <phi/render/ModelLibrary.hpp>
#include <phi/scene/Components.hpp>

namespace phi::editor {

const ComponentEditors::Entry* ComponentEditors::find(TypeId type) const {
    for (const Entry& entry : entries_) {
        if (entry.type == type) {
            return &entry;
        }
    }
    return nullptr;
}

ComponentEditors ComponentEditors::withEngineComponents() {
    ComponentEditors editors;

    editors.add<scene::Name>("Name").property("name", &scene::Name::value).readOnly();
    editors.add<scene::Transform>("Transform")
        .property("position", &scene::Transform::position).readOnly()  // the gizmo moves it
        .property("rotation", &scene::Transform::rotation)
        .property("scale", &scene::Transform::scale).range(0.01, 20.0);

    editors.add<render::Camera>("Camera")
        .property("fov", &render::Camera::verticalFov).displayName("vertical fov (rad)").range(0.1, 2.8)
        .property("near", &render::Camera::nearPlane).range(0.01, 10.0)
        .property("far", &render::Camera::farPlane).range(10.0, 5000.0)
        .property("primary", &render::Camera::primary);
    editors.add<render::MeshRenderer>("Mesh").property("visible", &render::MeshRenderer::visible);
    editors.add<render::ModelInstance>("Model").property("file", &render::ModelInstance::path).readOnly();
    editors.add<render::MaterialOverride>("Material")
        .property("tint", &render::MaterialOverride::tint).color()
        .property("metallic", &render::MaterialOverride::metallic).displayName("metallic (<0: model)").range(-1.0, 1.0)
        .property("roughness", &render::MaterialOverride::roughness).displayName("roughness (<0: model)").range(-1.0, 1.0)
        .property("emissive", &render::MaterialOverride::emissive).range(0.0, 20.0);
    editors.allowAdding<render::MaterialOverride>();

    editors.add<render::PointLight>("Point light")
        .property("color", &render::PointLight::color).color()
        .property("intensity", &render::PointLight::intensity).range(0.0, 100.0)
        .property("range", &render::PointLight::range).range(0.1, 100.0);
    editors.add<render::SpotLight>("Spot light")
        .property("color", &render::SpotLight::color).color()
        .property("intensity", &render::SpotLight::intensity).range(0.0, 200.0)
        .property("range", &render::SpotLight::range).range(0.1, 100.0)
        .property("inner angle", &render::SpotLight::innerAngle).range(0.0, 1.5)
        .property("outer angle", &render::SpotLight::outerAngle).range(0.0, 1.5)
        .property("shadows", &render::SpotLight::castShadows);
    editors.add<render::DirectionalLight>("Sun")
        .property("direction", &render::DirectionalLight::direction).range(-1.0, 1.0)
        .property("color", &render::DirectionalLight::color).color()
        .property("intensity", &render::DirectionalLight::intensity).range(0.0, 20.0)
        .property("ambient", &render::DirectionalLight::ambient).color()
        .property("shadows", &render::DirectionalLight::castShadows);
    editors.add<render::SkyLight>("Sky light")
        .property("zenith", &render::SkyLight::zenithColor).color()
        .property("horizon", &render::SkyLight::horizonColor).color()
        .property("ground", &render::SkyLight::groundColor).color()
        .property("intensity", &render::SkyLight::intensity).range(0.0, 4.0)
        .property("reflections", &render::SkyLight::reflectionIntensity).range(0.0, 4.0);
    editors.add<render::ExponentialHeightFog>("Height fog")
        .property("color", &render::ExponentialHeightFog::inscatteringColor).color()
        .property("density", &render::ExponentialHeightFog::density).range(0.0, 0.2)
        .property("falloff", &render::ExponentialHeightFog::heightFalloff).range(0.0, 2.0)
        .property("height", &render::ExponentialHeightFog::fogHeight).range(-100.0, 100.0)
        .property("start", &render::ExponentialHeightFog::startDistance).range(0.0, 500.0)
        .property("max opacity", &render::ExponentialHeightFog::maxOpacity).range(0.0, 1.0);

    editors.addNested<render::PostProcessSettings>("PostProcessSettings")
        .property("exposure", &render::PostProcessSettings::exposure).range(0.0, 8.0)
        .property("bloom", &render::PostProcessSettings::bloomIntensity).range(0.0, 1.0)
        .property("tone mapper", &render::PostProcessSettings::toneMapper)
        .enumValue("none", render::ToneMapper::None)
        .enumValue("aces", render::ToneMapper::Aces)
        .enumValue("agx", render::ToneMapper::AgX)
        .enumValue("reinhard", render::ToneMapper::Reinhard)
        .property("vignette", &render::PostProcessSettings::vignette).range(0.0, 1.0)
        .property("saturation", &render::PostProcessSettings::saturation).range(0.0, 2.0)
        .property("contrast", &render::PostProcessSettings::contrast).range(0.0, 2.0)
        .property("temperature", &render::PostProcessSettings::temperature).range(-1.0, 1.0)
        .property("ssao", &render::PostProcessSettings::ssaoIntensity).range(0.0, 1.0)
        .property("ssr", &render::PostProcessSettings::ssrIntensity).range(0.0, 1.0)
        .property("dof focus", &render::PostProcessSettings::dofFocusDistance).range(0.1, 200.0)
        .property("dof blur", &render::PostProcessSettings::dofMaxBlur).range(0.0, 32.0);
    editors.add<render::PostProcessVolume>("Post-process volume")
        .property("settings", &render::PostProcessVolume::settings)
        .property("extents", &render::PostProcessVolume::extents).range(0.0, 500.0)
        .property("blend radius", &render::PostProcessVolume::blendRadius).range(0.0, 50.0)
        .property("weight", &render::PostProcessVolume::blendWeight).range(0.0, 1.0)
        .property("unbound", &render::PostProcessVolume::unbound)
        .property("enabled", &render::PostProcessVolume::enabled);
    editors.add<render::Decal>("Decal")
        .property("color", &render::Decal::color).color()
        .property("opacity", &render::Decal::opacity).range(0.0, 1.0)
        .property("fade", &render::Decal::fade).range(0.0, 1.0)
        .property("visible", &render::Decal::visible);
    editors.add<render::CameraShake>("Camera shake")
        .property("trauma", &render::CameraShake::trauma).range(0.0, 1.0)
        .property("decay", &render::CameraShake::decayRate).range(0.0, 10.0)
        .property("frequency", &render::CameraShake::frequency).range(0.0, 100.0);

    editors.add<physics::RigidBody>("Rigid body")
        .property("mass", &physics::RigidBody::mass).range(0.01, 1000.0)
        .property("restitution", &physics::RigidBody::restitution).range(0.0, 1.0)
        .property("friction", &physics::RigidBody::friction).range(0.0, 2.0)
        .property("gravity scale", &physics::RigidBody::gravityScale).range(-2.0, 4.0)
        .property("linear damping", &physics::RigidBody::linearDamping).range(0.0, 10.0)
        .property("angular damping", &physics::RigidBody::angularDamping).range(0.0, 10.0)
        .property("asleep", &physics::RigidBody::asleep).readOnly();
    editors.add<physics::SphereCollider>("Sphere collider")
        .property("radius", &physics::SphereCollider::radius).range(0.01, 50.0);
    editors.add<physics::BoxCollider>("Box collider")
        .property("half extents", &physics::BoxCollider::halfExtents).range(0.01, 100.0);
    editors.add<physics::CapsuleCollider>("Capsule collider")
        .property("radius", &physics::CapsuleCollider::radius).range(0.01, 10.0)
        .property("half height", &physics::CapsuleCollider::halfHeight).range(0.0, 10.0);

    editors.add<particles::ParticleEmitter>("Particle emitter")
        .property("rate", &particles::ParticleEmitter::rate).range(0.0, 2000.0)
        .property("lifetime", &particles::ParticleEmitter::lifetime).range(0.01, 20.0)
        .property("speed", &particles::ParticleEmitter::speed).range(0.0, 50.0)
        .property("spread", &particles::ParticleEmitter::spread).range(0.0, 3.14159)
        .property("gravity", &particles::ParticleEmitter::gravity).range(-20.0, 20.0)
        .property("start color", &particles::ParticleEmitter::startColor).color()
        .property("end color", &particles::ParticleEmitter::endColor).color()
        .property("start size", &particles::ParticleEmitter::startSize).range(0.0, 5.0)
        .property("end size", &particles::ParticleEmitter::endSize).range(0.0, 5.0)
        .property("additive", &particles::ParticleEmitter::additive)
        .property("emitting", &particles::ParticleEmitter::emitting);
    editors.allowAdding<render::PointLight>();
    editors.allowAdding<render::SpotLight>();
    return editors;
}

}  // namespace phi::editor
