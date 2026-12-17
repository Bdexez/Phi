#pragma once

#include <phi/scene/Serialization.hpp>

#include <filesystem>

namespace sandbox {

/// Decode into a disposable world before replacing either the live world
/// or its last good file. The sandbox needs exactly one camera named Camera.
phi::Result<> validateScene(const phi::scene::ComponentSerializers& serializers, std::string_view text, bool studio);

/// Create an exclusive sibling, close and read it back, then replace the
/// destination with one rename. A failed operation leaves the old file alone.
phi::Result<> saveSceneFile(const std::filesystem::path& path, const phi::scene::ComponentSerializers& serializers,
                            std::string_view text, bool studio);

}  // namespace sandbox
