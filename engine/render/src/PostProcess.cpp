#include <phi/render/PostProcess.hpp>

#include <phi/scene/Components.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace phi::render {

namespace {

f32 boxDistance(const Vec3& localPoint, const Vec3& halfExtents) {
    const Vec3 q = glm::abs(localPoint) - glm::max(halfExtents, Vec3(0.0f));
    return glm::length(glm::max(q, Vec3(0.0f)));
}

f32 lerp(f32 a, f32 b, f32 t) {
    return a + (b - a) * t;
}

}  // namespace

PostProcessSettings blendPostProcessVolumes(const ecs::World& world, const Vec3& cameraPosition,
                                            const PostProcessSettings& base) {
    struct Entry {
        const PostProcessVolume* volume = nullptr;
        const scene::WorldTransform* transform = nullptr;
        u32 entityIndex = 0;
    };
    std::vector<Entry> entries;
    world.view<const PostProcessVolume>().each([&](ecs::Entity entity, const PostProcessVolume& vol) {
        if (!vol.enabled || !std::isfinite(vol.priority)) {
            return;
        }
        entries.push_back({&vol, world.tryGet<scene::WorldTransform>(entity), entity.index});
    });
    if (entries.empty()) {
        return base;
    }

    // Sort by ascending priority, breaking ties deterministically by entity slot.
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.volume->priority != b.volume->priority) {
            return a.volume->priority < b.volume->priority;
        }
        return a.entityIndex < b.entityIndex;
    });

    PostProcessSettings result = base;
    for (const Entry& entry : entries) {
        const PostProcessVolume& vol = *entry.volume;
        f32 weight = std::isfinite(vol.blendWeight) ? std::clamp(vol.blendWeight, 0.0f, 1.0f) : 0.0f;
        if (weight <= 0.0f) {
            continue;
        }
        if (!vol.unbound) {
            Vec3 localCamera = cameraPosition;
            if (entry.transform != nullptr) {
                const Mat4 inv = glm::inverse(entry.transform->matrix);
                localCamera = Vec3(inv * Vec4(cameraPosition, 1.0f));
            }
            const f32 dist = boxDistance(localCamera, vol.extents);
            if (dist > 0.0f) {
                const f32 radius = std::isfinite(vol.blendRadius) ? std::max(vol.blendRadius, 0.0f) : 0.0f;
                if (radius <= 1e-5f || dist >= radius) {
                    continue;
                }
                weight *= 1.0f - (dist / radius);
            }
        }
        if (weight <= 0.0f) {
            continue;
        }
        const PostProcessSettings& s = vol.settings;
        const auto safe = [](f32 v, f32 fallback) { return std::isfinite(v) ? v : fallback; };
        result.exposure = lerp(result.exposure, std::max(safe(s.exposure, result.exposure), 0.0f), weight);
        result.bloomIntensity =
            lerp(result.bloomIntensity, std::clamp(safe(s.bloomIntensity, result.bloomIntensity), 0.0f, 1.0f), weight);
        result.vignette = lerp(result.vignette, std::clamp(safe(s.vignette, result.vignette), 0.0f, 1.0f), weight);
        result.chromaticAberration =
            lerp(result.chromaticAberration,
                 std::clamp(safe(s.chromaticAberration, result.chromaticAberration), 0.0f, 0.1f), weight);
        result.saturation =
            lerp(result.saturation, std::clamp(safe(s.saturation, result.saturation), 0.0f, 3.0f), weight);
        result.contrast = lerp(result.contrast, std::clamp(safe(s.contrast, result.contrast), 0.0f, 3.0f), weight);
        result.temperature =
            lerp(result.temperature, std::clamp(safe(s.temperature, result.temperature), -1.0f, 1.0f), weight);
        result.tint = lerp(result.tint, std::clamp(safe(s.tint, result.tint), -1.0f, 1.0f), weight);
        const Vec3 filter(std::max(safe(s.colorFilter.r, 1.0f), 0.0f),
                          std::max(safe(s.colorFilter.g, 1.0f), 0.0f),
                          std::max(safe(s.colorFilter.b, 1.0f), 0.0f));
        result.colorFilter = glm::mix(result.colorFilter, filter, weight);
        result.ssaoIntensity =
            lerp(result.ssaoIntensity, std::clamp(safe(s.ssaoIntensity, result.ssaoIntensity), 0.0f, 1.0f), weight);
        result.ssaoRadius =
            lerp(result.ssaoRadius, std::clamp(safe(s.ssaoRadius, result.ssaoRadius), 0.05f, 5.0f), weight);
        result.minExposure =
            lerp(result.minExposure, std::clamp(safe(s.minExposure, result.minExposure), 0.01f, 100.0f), weight);
        result.maxExposure =
            lerp(result.maxExposure, std::clamp(safe(s.maxExposure, result.maxExposure), 0.01f, 100.0f), weight);
        result.exposureAdaptationSpeed =
            lerp(result.exposureAdaptationSpeed,
                 std::clamp(safe(s.exposureAdaptationSpeed, result.exposureAdaptationSpeed), 0.0f, 50.0f), weight);
        result.autoExposureKey =
            lerp(result.autoExposureKey, std::clamp(safe(s.autoExposureKey, result.autoExposureKey), 0.01f, 1.0f),
                 weight);
        result.ssrIntensity =
            lerp(result.ssrIntensity, std::clamp(safe(s.ssrIntensity, result.ssrIntensity), 0.0f, 1.0f), weight);
        result.ssrMaxDistance =
            lerp(result.ssrMaxDistance, std::clamp(safe(s.ssrMaxDistance, result.ssrMaxDistance), 1.0f, 100.0f),
                 weight);
        result.dofFocusDistance =
            lerp(result.dofFocusDistance, std::clamp(safe(s.dofFocusDistance, result.dofFocusDistance), 0.1f, 500.0f),
                 weight);
        result.dofFocusRange =
            lerp(result.dofFocusRange, std::clamp(safe(s.dofFocusRange, result.dofFocusRange), 0.05f, 200.0f),
                 weight);
        result.dofMaxBlur =
            lerp(result.dofMaxBlur, std::clamp(safe(s.dofMaxBlur, result.dofMaxBlur), 0.0f, 32.0f), weight);
        result.sharpen = lerp(result.sharpen, std::clamp(safe(s.sharpen, result.sharpen), 0.0f, 1.0f), weight);
        if (weight >= 0.5f) {
            result.toneMapper = s.toneMapper;
            result.autoExposure = s.autoExposure;
        }
    }
    return result;
}

}  // namespace phi::render
