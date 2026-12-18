#include <phi/render/Serialization.hpp>

#include <phi/render/CameraShake.hpp>
#include <phi/render/Components.hpp>
#include <phi/render/ModelLibrary.hpp>

#include <cmath>

namespace phi::render {

using scene::EntityRefs;
using scene::Fields;
using scene::formatField;
using scene::parseField;

namespace {

// Chains field parsers, stopping at the first failure.
template <class... Parsers>
Result<> parseAll(Parsers&&... parsers) {
    Result<> result;
    ((result ? (result = parsers(), 0) : 0), ...);
    return result;
}

}  // namespace

void addComponentSerializers(scene::ComponentSerializers& serializers) {
    serializers.add<ModelInstance>(
        "Model", [](const ModelInstance& model, Fields& out, const EntityRefs&) { out["path"] = model.path; },
        [](ModelInstance& model, const Fields& in, const EntityRefs&) { return parseField(in, "path", model.path); });
    serializers.add<MaterialOverride>(
        "MaterialOverride",
        [](const MaterialOverride& look, Fields& out, const EntityRefs&) {
            out["tint"] = formatField(look.tint);
            out["metallic"] = formatField(look.metallic);
            out["roughness"] = formatField(look.roughness);
            out["emissive"] = formatField(look.emissive);
        },
        [](MaterialOverride& look, const Fields& in, const EntityRefs&) {
            return parseAll([&] { return parseField(in, "tint", look.tint); },
                            [&] { return parseField(in, "metallic", look.metallic); },
                            [&] { return parseField(in, "roughness", look.roughness); },
                            [&] { return parseField(in, "emissive", look.emissive); });
        });
    serializers.add<Camera>(
        "Camera",
        [](const Camera& camera, Fields& out, const EntityRefs&) {
            out["vertical_fov"] = formatField(camera.verticalFov);
            out["near"] = formatField(camera.nearPlane);
            out["far"] = formatField(camera.farPlane);
            out["primary"] = formatField(camera.primary);
        },
        [](Camera& camera, const Fields& in, const EntityRefs&) {
            return parseAll([&] { return parseField(in, "vertical_fov", camera.verticalFov); },
                            [&] { return parseField(in, "near", camera.nearPlane); },
                            [&] { return parseField(in, "far", camera.farPlane); },
                            [&] { return parseField(in, "primary", camera.primary); });
        });
    serializers.add<DirectionalLight>(
        "DirectionalLight",
        [](const DirectionalLight& light, Fields& out, const EntityRefs&) {
            out["direction"] = formatField(light.direction);
            out["color"] = formatField(light.color);
            out["intensity"] = formatField(light.intensity);
            out["ambient"] = formatField(light.ambient);
            out["cast_shadows"] = formatField(light.castShadows);
        },
        [](DirectionalLight& light, const Fields& in, const EntityRefs&) {
            return parseAll([&] { return parseField(in, "direction", light.direction); },
                            [&] { return parseField(in, "color", light.color); },
                            [&] { return parseField(in, "intensity", light.intensity); },
                            [&] { return parseField(in, "ambient", light.ambient); },
                            [&] { return parseField(in, "cast_shadows", light.castShadows); });
        });
    serializers.add<SpotLight>(
        "SpotLight",
        [](const SpotLight& light, Fields& out, const EntityRefs&) {
            out["color"] = formatField(light.color);
            out["intensity"] = formatField(light.intensity);
            out["range"] = formatField(light.range);
            out["inner_angle"] = formatField(light.innerAngle);
            out["outer_angle"] = formatField(light.outerAngle);
            out["cast_shadows"] = formatField(light.castShadows);
        },
        [](SpotLight& light, const Fields& in, const EntityRefs&) {
            return parseAll([&] { return parseField(in, "color", light.color); },
                            [&] { return parseField(in, "intensity", light.intensity); },
                            [&] { return parseField(in, "range", light.range); },
                            [&] { return parseField(in, "inner_angle", light.innerAngle); },
                            [&] { return parseField(in, "outer_angle", light.outerAngle); },
                            [&] { return parseField(in, "cast_shadows", light.castShadows); });
        });
    serializers.add<PointLight>(
        "PointLight",
        [](const PointLight& light, Fields& out, const EntityRefs&) {
            out["color"] = formatField(light.color);
            out["intensity"] = formatField(light.intensity);
            out["range"] = formatField(light.range);
        },
        [](PointLight& light, const Fields& in, const EntityRefs&) {
            return parseAll([&] { return parseField(in, "color", light.color); },
                            [&] { return parseField(in, "intensity", light.intensity); },
                            [&] { return parseField(in, "range", light.range); });
        });
    serializers.add<SkyLight>(
        "SkyLight",
        [](const SkyLight& sky, Fields& out, const EntityRefs&) {
            out["zenith_color"] = formatField(sky.zenithColor);
            out["horizon_color"] = formatField(sky.horizonColor);
            out["ground_color"] = formatField(sky.groundColor);
            out["intensity"] = formatField(sky.intensity);
            out["reflection_intensity"] = formatField(sky.reflectionIntensity);
        },
        [](SkyLight& sky, const Fields& in, const EntityRefs&) {
            return parseAll([&] { return parseField(in, "zenith_color", sky.zenithColor); },
                            [&] { return parseField(in, "horizon_color", sky.horizonColor); },
                            [&] { return parseField(in, "ground_color", sky.groundColor); },
                            [&] { return parseField(in, "intensity", sky.intensity); },
                            [&] { return parseField(in, "reflection_intensity", sky.reflectionIntensity); });
        });
    serializers.add<ExponentialHeightFog>(
        "ExponentialHeightFog",
        [](const ExponentialHeightFog& fog, Fields& out, const EntityRefs&) {
            out["inscattering_color"] = formatField(fog.inscatteringColor);
            out["density"] = formatField(fog.density);
            out["height_falloff"] = formatField(fog.heightFalloff);
            out["fog_height"] = formatField(fog.fogHeight);
            out["start_distance"] = formatField(fog.startDistance);
            out["max_opacity"] = formatField(fog.maxOpacity);
            out["directional_inscattering_color"] = formatField(fog.directionalInscatteringColor);
            out["directional_inscattering_exponent"] = formatField(fog.directionalInscatteringExponent);
            out["directional_inscattering_intensity"] = formatField(fog.directionalInscatteringIntensity);
        },
        [](ExponentialHeightFog& fog, const Fields& in, const EntityRefs&) {
            return parseAll(
                [&] { return parseField(in, "inscattering_color", fog.inscatteringColor); },
                [&] { return parseField(in, "density", fog.density); },
                [&] { return parseField(in, "height_falloff", fog.heightFalloff); },
                [&] { return parseField(in, "fog_height", fog.fogHeight); },
                [&] { return parseField(in, "start_distance", fog.startDistance); },
                [&] { return parseField(in, "max_opacity", fog.maxOpacity); },
                [&] { return parseField(in, "directional_inscattering_color", fog.directionalInscatteringColor); },
                [&] {
                    return parseField(in, "directional_inscattering_exponent", fog.directionalInscatteringExponent);
                },
                [&] {
                    return parseField(in, "directional_inscattering_intensity", fog.directionalInscatteringIntensity);
                });
        });
    serializers.add<PostProcessVolume>(
        "PostProcessVolume",
        [](const PostProcessVolume& vol, Fields& out, const EntityRefs&) {
            out["exposure"] = formatField(vol.settings.exposure);
            out["bloom_intensity"] = formatField(vol.settings.bloomIntensity);
            out["tone_mapper"] = formatField(static_cast<u32>(vol.settings.toneMapper));
            out["vignette"] = formatField(vol.settings.vignette);
            out["chromatic_aberration"] = formatField(vol.settings.chromaticAberration);
            out["saturation"] = formatField(vol.settings.saturation);
            out["contrast"] = formatField(vol.settings.contrast);
            out["temperature"] = formatField(vol.settings.temperature);
            out["tint"] = formatField(vol.settings.tint);
            out["color_filter"] = formatField(vol.settings.colorFilter);
            out["ssao_intensity"] = formatField(vol.settings.ssaoIntensity);
            out["ssao_radius"] = formatField(vol.settings.ssaoRadius);
            out["auto_exposure"] = formatField(vol.settings.autoExposure);
            out["min_exposure"] = formatField(vol.settings.minExposure);
            out["max_exposure"] = formatField(vol.settings.maxExposure);
            out["exposure_adaptation_speed"] = formatField(vol.settings.exposureAdaptationSpeed);
            out["auto_exposure_key"] = formatField(vol.settings.autoExposureKey);
            out["ssr_intensity"] = formatField(vol.settings.ssrIntensity);
            out["ssr_max_distance"] = formatField(vol.settings.ssrMaxDistance);
            out["dof_focus_distance"] = formatField(vol.settings.dofFocusDistance);
            out["dof_focus_range"] = formatField(vol.settings.dofFocusRange);
            out["dof_max_blur"] = formatField(vol.settings.dofMaxBlur);
            out["sharpen"] = formatField(vol.settings.sharpen);
            out["extents"] = formatField(vol.extents);
            out["blend_radius"] = formatField(vol.blendRadius);
            out["blend_weight"] = formatField(vol.blendWeight);
            out["priority"] = formatField(vol.priority);
            out["unbound"] = formatField(vol.unbound);
            out["enabled"] = formatField(vol.enabled);
        },
        [](PostProcessVolume& vol, const Fields& in, const EntityRefs&) -> Result<> {
            u32 toneMapper = static_cast<u32>(vol.settings.toneMapper);
            const auto parsed = parseAll(
                [&] { return parseField(in, "exposure", vol.settings.exposure); },
                [&] { return parseField(in, "bloom_intensity", vol.settings.bloomIntensity); },
                [&] { return parseField(in, "tone_mapper", toneMapper); },
                [&] { return parseField(in, "vignette", vol.settings.vignette); },
                [&] { return parseField(in, "chromatic_aberration", vol.settings.chromaticAberration); },
                [&] { return parseField(in, "saturation", vol.settings.saturation); },
                [&] { return parseField(in, "contrast", vol.settings.contrast); },
                [&] { return parseField(in, "temperature", vol.settings.temperature); },
                [&] { return parseField(in, "tint", vol.settings.tint); },
                [&] { return parseField(in, "color_filter", vol.settings.colorFilter); },
                [&] { return parseField(in, "ssao_intensity", vol.settings.ssaoIntensity); },
                [&] { return parseField(in, "ssao_radius", vol.settings.ssaoRadius); },
                [&] { return parseField(in, "auto_exposure", vol.settings.autoExposure); },
                [&] { return parseField(in, "min_exposure", vol.settings.minExposure); },
                [&] { return parseField(in, "max_exposure", vol.settings.maxExposure); },
                [&] { return parseField(in, "exposure_adaptation_speed", vol.settings.exposureAdaptationSpeed); },
                [&] { return parseField(in, "auto_exposure_key", vol.settings.autoExposureKey); },
                [&] { return parseField(in, "ssr_intensity", vol.settings.ssrIntensity); },
                [&] { return parseField(in, "ssr_max_distance", vol.settings.ssrMaxDistance); },
                [&] { return parseField(in, "dof_focus_distance", vol.settings.dofFocusDistance); },
                [&] { return parseField(in, "dof_focus_range", vol.settings.dofFocusRange); },
                [&] { return parseField(in, "dof_max_blur", vol.settings.dofMaxBlur); },
                [&] { return parseField(in, "sharpen", vol.settings.sharpen); },
                [&] { return parseField(in, "extents", vol.extents); },
                [&] { return parseField(in, "blend_radius", vol.blendRadius); },
                [&] { return parseField(in, "blend_weight", vol.blendWeight); },
                [&] { return parseField(in, "priority", vol.priority); },
                [&] { return parseField(in, "unbound", vol.unbound); },
                [&] { return parseField(in, "enabled", vol.enabled); });
            const auto& s = vol.settings;
            if (parsed && (!std::isfinite(s.ssrIntensity) || !std::isfinite(s.ssrMaxDistance) ||
                           !std::isfinite(s.dofFocusDistance) || !std::isfinite(s.dofFocusRange) ||
                           !std::isfinite(s.dofMaxBlur) || !std::isfinite(s.sharpen) ||
                           !std::isfinite(vol.priority))) {
                return fail("non-finite reflection, focus or volume priority");
            }
            if (parsed) {
                vol.settings.toneMapper =
                    toneMapper <= static_cast<u32>(ToneMapper::Reinhard) ? static_cast<ToneMapper>(toneMapper)
                                                                         : ToneMapper::Aces;
            }
            return parsed;
        });

    serializers.add<CameraShake>(
        "CameraShake",
        [](const CameraShake& shake, Fields& out, const EntityRefs&) {
            out["decay_rate"] = formatField(shake.decayRate);
            out["frequency"] = formatField(shake.frequency);
            out["max_offset"] = formatField(shake.maxOffset);
            out["max_rotation"] = formatField(shake.maxRotation);
        },
        [](CameraShake& shake, const Fields& in, const EntityRefs&) -> Result<> {
            return parseAll(
                [&] { return parseField(in, "decay_rate", shake.decayRate); },
                [&] { return parseField(in, "frequency", shake.frequency); },
                [&] { return parseField(in, "max_offset", shake.maxOffset); },
                [&] { return parseField(in, "max_rotation", shake.maxRotation); });
        });
}

}  // namespace phi::render
