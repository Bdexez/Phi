#pragma once

#include <phi/scene/Serialization.hpp>

namespace phi::render {

/// Registers Camera, DirectionalLight, PointLight, SpotLight, SkyLight and
/// ExponentialHeightFog with scene files, ModelInstance (as "Model", by
/// path) and MaterialOverride.
/// MeshRenderer is left out: its handles only mean something to the
/// renderer that created them; addMeshRendererSerializer (ResourceNames.hpp)
/// saves it by name.
void addComponentSerializers(scene::ComponentSerializers& serializers);

}  // namespace phi::render
