#pragma once

#include "Hierarchy.hpp"
#include "Project.hpp"

#include <phi/core/Engine.hpp>
#include <phi/ui/Ui.hpp>

namespace sandbox {

/// Project catalogue and per-primitive overrides. Draft sliders only allocate
/// a material when the user explicitly applies the group of changes.
class Browser {
public:
    void start(phi::Engine& engine);
    bool draw(phi::Engine& engine, Project& project, phi::scene::Scene& level, const phi::platform::InputState& input,
              phi::ecs::Entity& selected, TransformEditor& history, const phi::Vec3& position);
    bool wantsPointer() const { return visible_ && ui_.wantsPointer(); }

private:
    void message(const phi::Result<>& result);
    phi::ui::Context ui_;
    phi::Subscription text_;
    std::string path_, id_, status_;
    bool visible_ = false, typing_ = false;
    phi::render::MaterialHandle current_;
    phi::render::MaterialDesc draft_;
};

}  // namespace sandbox
