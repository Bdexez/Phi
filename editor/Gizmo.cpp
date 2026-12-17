#include "Gizmo.hpp"

#include <phi/core/Log.hpp>

#include <cmath>

namespace sandbox {
using namespace phi;

namespace {
Mat4* instanceMatrix(ecs::World& world, ecs::Entity entity, usize index) {
    auto* batch = world.tryGet<render::InstancedMesh>(entity);
    return batch && index < batch->instances.size() ? &batch->instances[index] : nullptr;
}
}  // namespace

bool Gizmo::draw(ecs::World& world, const Hit& hit, const Mat4& vp, Extent2D extent,
                 render::DebugDraw& debug, const ui::Input& mouse, bool blocked, bool cancel,
                 TransformEditor& history, std::span<const ecs::Entity> selection) {
    if (drag_) {
        const auto d = *drag_;
        auto* pose = world.tryGet<scene::Transform>(d.hit.entity);
        auto* instance = d.hit.instance ? instanceMatrix(world, d.hit.entity, *d.hit.instance) : nullptr;
        if (!pose || (d.hit.instance && !instance)) {
            drag_.reset();
            return true;
        }
        if (cancel || hit.entity != d.hit.entity || hit.instance != d.hit.instance) {
            if (instance) *instance = d.base;
            else *pose = d.original;
            drag_.reset();
            return true;
        }
        float delta = glm::dot(mouse.pointer - d.mouse, d.pixels) / glm::dot(d.pixels, d.pixels);
        const float step = mode == Mode::Rotate ? glm::radians(15.0f) : mode == Mode::Scale ? 0.1f : 0.25f;
        if (snap) delta = std::round(delta / step) * step;
        Mat4 change(1);
        if (mode == Mode::Move) change = glm::translate(change, delta * d.axis);
        if (mode == Mode::Rotate) change = glm::rotate(change, delta, d.axis);
        if (mode == Mode::Scale) {
            const Mat3 scale = Mat3(1) + glm::max(-0.99f, delta) * glm::outerProduct(d.axis, d.axis);
            change = Mat4(scale);
        }
        const Mat4 global = d.parent * d.base;
        const Vec3 pivot(global[3]);
        const Mat4 next = delta == 0 ? d.base : glm::inverse(d.parent) * glm::translate(Mat4(1), pivot) *
                          change * glm::translate(Mat4(1), -pivot) * global;
        const auto localPose = scene::decomposeTransform(next);
        if (instance && localPose) *instance = next;
        if (!instance && localPose) *pose = delta == 0 ? d.original : *localPose;
        if (mouse.released || !mouse.down) {
            if (mode == Mode::Move && !instance && selection.size() > 1) {
                *pose = d.original;
                if (auto result = history.translate(world, selection, delta * d.axis); !result) {
                    log::warn("studio", "group translation cancelled: {}", result.error().message);
                }
            } else if (instance && *instance != d.base) {
                history.property(world, d.hit.entity, [index = *d.hit.instance, before = d.base]
                                 (ecs::World& w, ecs::Entity e) mutable {
                    auto* matrix = instanceMatrix(w, e, index);
                    if (!matrix) return false;
                    std::swap(*matrix, before);
                    return true;
                });
            } else if (!instance && pose->localMatrix() != d.base) {
                history.property(world, d.hit.entity, [before = d.original](ecs::World& w, ecs::Entity e) mutable {
                    std::swap(w.get<scene::Transform>(e), before);
                    return true;
                });
            }
            drag_.reset();
        }
        return true;
    }

    const auto* pose = world.tryGet<scene::Transform>(hit.entity);
    const auto* transform = world.tryGet<scene::WorldTransform>(hit.entity);
    if (!pose || !transform || world.has<render::Camera>(hit.entity)) return false;
    Mat4 base = pose->localMatrix(), parent(1);
    if (hit.instance) {
        const auto* matrix = instanceMatrix(world, hit.entity, *hit.instance);
        if (!matrix) return false;
        base = *matrix;
        parent = transform->matrix;
    } else if (const auto* link = world.tryGet<scene::Parent>(hit.entity)) {
        const auto* frame = world.tryGet<scene::WorldTransform>(link->entity);
        if (!frame) return false;
        parent = frame->matrix;
    }
    if (std::abs(glm::determinant(parent)) < 1e-8f) return false;
    const Mat4 global = parent * base;
    const Vec4 clip = vp * global[3];
    if (clip.w <= 0 || clip.z < 0 || clip.z > clip.w) return false;
    const Vec2 half = Vec2(extent.width, extent.height) * 0.5f;
    const Vec2 center = (Vec2(clip) / clip.w + Vec2(1)) * half;
    float closest = 8;
    for (int i = 0; i < 3; ++i) {
        const Vec3 axis = local ? glm::normalize(Vec3(global[i])) : Vec3(Mat3(1)[i]);
        const Vec4 differential = vp * Vec4(axis, 0);
        const Vec2 pixels = (Vec2(differential) - Vec2(clip) * (differential.w / clip.w)) * half / clip.w;
        const float length = glm::length(pixels);
        if (!std::isfinite(length) || length < 2) continue;
        const Vec2 direction = pixels / length;
        const Vec2 end = center + direction * 68.0f;
        Vec4 color(0.25f, 0.25f, 0.25f, 1);
        color[i] = 1;
        debug.screenLine(center, end, color);
        debug.screenRect(end - Vec2(4), end + Vec2(4), color);
        const auto offset = mouse.pointer - center;
        const auto distance = glm::length(offset - direction * std::clamp(glm::dot(offset, direction), 12.0f, 68.0f));
        if (mouse.pressed && !blocked && distance < closest) {
            closest = distance;
            drag_ = Drag{hit, base, parent, *pose, axis, mouse.pointer, pixels};
        }
    }
    return active();
}

}  // namespace sandbox
