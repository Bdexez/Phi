#include "../../samples/sandbox/src/SceneDocument.hpp"

#include <phi/core/FileSystem.hpp>
#include <phi/render/Components.hpp>
#include <phi/render/Serialization.hpp>
#include <phi/scene/Scene.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <format>

using namespace phi;

TEST(SceneDocument, FailedValidationAndWritesPreserveTheLastGoodFile) {
    const auto root = std::filesystem::temp_directory_path() /
        std::format("phi-doc-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    ASSERT_TRUE(std::filesystem::create_directory(root));
    const auto path = root / "level.ini";
    auto serializers = scene::ComponentSerializers::withSceneComponents();
    render::addComponentSerializers(serializers);
    scene::Scene scene("studio");
    auto& world = scene.world();
    world.emplace<render::Camera>(scene.createEntity("Camera"));
    const auto lens = scene.createEntity("Studio lens");
    world.emplace<render::PostProcessVolume>(lens);
    const auto first = serializers.save(world);
    ASSERT_TRUE(sandbox::saveSceneFile(path, serializers, first, true));
    world.get<render::PostProcessVolume>(lens).settings.ssrIntensity = 0.75f;
    const auto second = serializers.save(world);
    ASSERT_NE(first, second);
    ASSERT_TRUE(sandbox::saveSceneFile(path, serializers, second, true));
    EXPECT_FALSE(sandbox::saveSceneFile(path, serializers, "not a scene", true));
    EXPECT_FALSE(sandbox::saveSceneFile(path / "nested", serializers, first, true));
    EXPECT_FALSE(sandbox::saveSceneFile(root, serializers, first, true));
    world.destroy(lens);
    EXPECT_FALSE(sandbox::saveSceneFile(path, serializers, serializers.save(world), true));
    EXPECT_TRUE(sandbox::validateScene(serializers, serializers.save(world), false));
    const auto saved = fs::readTextFile(path);
    ASSERT_TRUE(saved);
    EXPECT_EQ(*saved, second);
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator(root), std::filesystem::directory_iterator{}), 1);
    std::filesystem::remove_all(root);
}
