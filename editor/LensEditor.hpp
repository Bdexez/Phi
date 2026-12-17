#pragma once

#include "Roles.hpp"
#include "Hierarchy.hpp"

#include <phi/render/Components.hpp>
#include <phi/scene/Scene.hpp>

#include <deque>
#include <optional>
#include <unordered_map>

namespace sandbox {

/// Only the properties owned by this editor. Restoring a drag must not
/// overwrite changes to exposure, blend weight or the rest of the scene.
struct LensValues {
    bool enabled;
    float intensity;
    float distance;
    float focus;
    float range;
    float blur;

    explicit LensValues(const phi::render::PostProcessVolume& volume)
        : enabled(volume.enabled), intensity(volume.settings.ssrIntensity), distance(volume.settings.ssrMaxDistance),
          focus(volume.settings.dofFocusDistance), range(volume.settings.dofFocusRange), blur(volume.settings.dofMaxBlur) {}

    bool operator==(const LensValues&) const = default;

    void apply(phi::render::PostProcessVolume& volume) const {
        volume.enabled = enabled;
        volume.settings.ssrIntensity = intensity;
        volume.settings.ssrMaxDistance = distance;
        volume.settings.dofFocusDistance = focus;
        volume.settings.dofFocusRange = range;
        volume.settings.dofMaxBlur = blur;
    }
};

class LensEditor {
public:
    static constexpr auto kName = "Studio lens";
    static constexpr phi::usize kCapacity = 64;

    void shareHistory(TransformEditor& history, const phi::scene::ComponentSerializers& serializers) {
        history_ = &history;
        serializers_ = &serializers;
    }

    // Bind only on scene replacement. Never silently retarget by name after a deletion.
    bool bind(const phi::scene::Scene& scene) {
        *this = {};
        markSaved(scene.world());
        target_ = role(scene, "lens");
        if (target_.valid()) {
            saved_ = read(scene.world());
            return saved_.has_value();
        }
        const auto matches = scene.findAll(kName);
        if (matches.size() != 1) {
            return false;
        }
        target_ = matches.front();
        saved_ = read(scene.world());
        return saved_.has_value();
    }

    [[nodiscard]] std::optional<LensValues> read(const phi::ecs::World& world) const {
        if (const auto* volume = world.tryGet<phi::render::PostProcessVolume>(target_)) {
            return LensValues(*volume);
        }
        return {};
    }

    [[nodiscard]] bool dirty(const phi::ecs::World& world) const { return saved_ != read(world); }
    void markSaved(const phi::ecs::World& world) {
        saved_ = read(world);
        baselines_.clear();
        world.view<const phi::render::PostProcessVolume>().each(
            [&](phi::ecs::Entity entity, const phi::render::PostProcessVolume& value) {
                baselines_.emplace(entity, LensValues(value));
            });
    }
    phi::ecs::Entity target() const { return target_; }

    void select(const phi::ecs::World& world, phi::ecs::Entity entity) {
        if (entity == target_ || preview_ || !world.has<phi::render::PostProcessVolume>(entity)) return;
        finish(world);
        target_ = entity;
        saved_.reset();
        if (auto it = baselines_.find(entity); it != baselines_.end()) saved_ = it->second;
        undo_.clear();
        redo_.clear();
    }

    void edit(phi::ecs::World& world, const LensValues& next, bool dragging = false) {
        auto* volume = world.tryGet<phi::render::PostProcessVolume>(target_);
        if (!volume || preview_) {
            return;
        }
        const LensValues current(*volume);
        if (current != next) {
            if (!start_) {
                start_ = current;
            }
            next.apply(*volume);
        }
        if (!dragging) {
            finish(world);
        }
    }

    void finish(const phi::ecs::World& world) {
        if (start_ && read(world) != start_) {
            if (history_) {
                history_->property(world, target_, [value = *start_](phi::ecs::World& w, phi::ecs::Entity e) mutable {
                    auto* volume = w.tryGet<phi::render::PostProcessVolume>(e);
                    if (!volume) return false;
                    const LensValues previous(*volume);
                    value.apply(*volume);
                    value = previous;
                    return true;
                });
                start_.reset();
                return;
            }
            if (undo_.size() == kCapacity) {
                undo_.pop_front();
            }
            undo_.push_back(*start_);
            redo_.clear();
        }
        start_.reset();
    }

    bool undo(phi::ecs::World& world) {
        finish(world);
        return history_ ? history_->undo(world, serializers_) : transfer(world, undo_, redo_);
    }
    bool redo(phi::ecs::World& world) {
        finish(world);
        return history_ ? history_->redo(world, serializers_) : transfer(world, redo_, undo_);
    }

    // Only during rendering. F5 always sees the edited settings.
    void previewSaved(phi::ecs::World& world) {
        if (auto* volume = world.tryGet<phi::render::PostProcessVolume>(target_); volume && saved_ && !preview_) {
            preview_.emplace(*volume);
            saved_->apply(*volume);
        }
    }
    void endPreview(phi::ecs::World& world) {
        if (preview_) {
            if (auto* volume = world.tryGet<phi::render::PostProcessVolume>(target_)) {
                preview_->apply(*volume);
            }
            preview_.reset();
        }
    }

private:
    bool transfer(phi::ecs::World& world, std::deque<LensValues>& from, std::deque<LensValues>& to) {
        finish(world);
        auto* volume = world.tryGet<phi::render::PostProcessVolume>(target_);
        if (!volume || preview_ || from.empty()) {
            return false;
        }
        to.emplace_back(*volume);
        from.back().apply(*volume);
        from.pop_back();
        return true;
    }

    TransformEditor* history_ = nullptr;
    const phi::scene::ComponentSerializers* serializers_ = nullptr;
    std::unordered_map<phi::ecs::Entity, LensValues> baselines_;
    phi::ecs::Entity target_;
    std::optional<LensValues> start_, saved_, preview_;
    std::deque<LensValues> undo_, redo_;
};

}  // namespace sandbox
