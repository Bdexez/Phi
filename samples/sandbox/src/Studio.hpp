#pragma once

#include <phi/render/Renderer.hpp>
#include <phi/render/ResourceNames.hpp>
#include <phi/scene/Scene.hpp>

namespace sandbox {

/// Shared by the interactive sandbox and the offscreen image checks.
phi::ecs::Entity buildStudio(phi::scene::Scene& level, phi::render::IRenderer& renderer,
                             phi::render::ResourceNames& names);

}  // namespace sandbox
