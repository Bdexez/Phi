#include "Hierarchy.hpp"
#include "../../samples/sandbox/src/StudioSerializers.hpp"
#include "SceneDocument.hpp"

#include <phi/core/FileSystem.hpp>
#include <phi/render/Components.hpp>
#include <phi/render/Model.hpp>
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

TEST(SceneDocument, StudioPreservesBatchesAndDetailAcrossSavePlayAndUndo) {
    animation::ClipNames clips;
    render::ResourceNames names;
    const render::MeshHandle fine{11, 1}, coarse{12, 1};
    const render::MaterialHandle paint{2, 1};
    names.name(fine, "fine");
    names.name(coarse, "coarse");
    names.name(paint, "paint");
    const auto registry = sandbox::studioSerializers(clips, &names);
    scene::Scene edit("edit");
    auto& world = edit.world();
    world.emplace<render::Camera>(edit.createEntity("Camera"));
    world.emplace<render::PostProcessVolume>(edit.createEntity("Studio lens"));
    const auto root = edit.createEntity("Batch");
    const auto child = edit.createEntity("Detail");
    ASSERT_TRUE(scene::setParent(world, child, root));
    const std::vector<Mat4> transforms{Mat4(1), glm::translate(Mat4(1), Vec3(1, 2, 3)),
                                      glm::scale(Mat4(1), Vec3(0.5f, 2, 1))};
    world.emplace<render::InstancedMesh>(root, fine, paint, transforms, false, false);
    world.emplace<render::MeshRenderer>(child, fine, paint, true);
    world.emplace<render::LodGroup>(child, std::vector<render::LodLevel>{{fine, 0.6f}, {coarse, 0}}, 1.5f, 1);
    const auto check = [&](scene::Scene& copy) {
        SCOPED_TRACE(copy.name());
        auto& w = copy.world();
        const auto batch = copy.find("Batch"), detail = copy.find("Detail");
        EXPECT_TRUE(w.has<render::Camera>(copy.find("Camera")));
        EXPECT_TRUE(w.has<render::PostProcessVolume>(copy.find("Studio lens")));
        ASSERT_TRUE(w.has<scene::Parent>(detail));
        EXPECT_EQ(w.get<scene::Parent>(detail).entity, batch);
        EXPECT_EQ(w.get<render::MeshRenderer>(detail).material, paint);
        EXPECT_TRUE(w.has<render::InstancedMesh>(batch));
        EXPECT_TRUE(w.has<render::LodGroup>(detail));
        if (const auto* group = w.tryGet<render::LodGroup>(detail)) {
            ASSERT_EQ(group->levels.size(), 2u);
            EXPECT_EQ(group->levels[0].mesh, fine);
            EXPECT_EQ(group->levels[0].minScreenSize, 0.6f);
            EXPECT_EQ(group->levels[1].mesh, coarse);
            EXPECT_EQ(group->levels[1].minScreenSize, 0);
            EXPECT_EQ(group->lodBias, 1.5f);
            EXPECT_EQ(group->shadowLod, 1);
        }
        if (const auto* mesh = w.tryGet<render::InstancedMesh>(batch)) {
            EXPECT_EQ(mesh->instances, transforms);
            EXPECT_EQ(mesh->mesh, fine);
            EXPECT_EQ(mesh->material, paint);
            EXPECT_FALSE(mesh->visible);
            EXPECT_FALSE(mesh->castShadows);
        }
    };
    check(edit);
    const auto path = std::filesystem::temp_directory_path() /
        std::format("phi-batch-{}.ini", std::chrono::steady_clock::now().time_since_epoch().count());
    ASSERT_TRUE(sandbox::saveSceneFile(path, registry, registry.save(world), true));
    const auto data = fs::readTextFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(data);
    scene::Scene reopened("disk"), play("play");
    reopened.createEntity("unrelated");
    ASSERT_TRUE(registry.load(reopened.world(), *data));
    check(reopened);
    ASSERT_TRUE(registry.load(play.world(), registry.save(world)));
    check(play);
    sandbox::TransformEditor editor;
    ASSERT_TRUE(editor.erase(world, root, registry));
    ASSERT_TRUE(editor.undo(world, &registry));
    EXPECT_NE(root, edit.find("Batch"));
    check(edit);
}

TEST(SceneDocument, InvalidBatchOrDetailDataRollsBack) {
    animation::ClipNames clips;
    render::ResourceNames names;
    names.name(render::MeshHandle{0, 1}, "box");
    names.name(render::MaterialHandle{1, 1}, "paint");
    const auto registry = sandbox::studioSerializers(clips, &names);
    ecs::World world;
    const auto kept = world.create();
    for (const auto* bad : {"LodGroup.count = 4294967295", "LodGroup.count = 0\nLodGroup.shadow = 0",
                            "LodGroup.count = 0\nLodGroup.bias = -1",
                            "LodGroup.count = 1\nLodGroup.mesh.0 = missing\nLodGroup.threshold.0 = 0",
                            "InstancedMesh.mesh = box\nInstancedMesh.material = paint\nInstancedMesh.count = 1",
                            "InstancedMesh.mesh = box\nInstancedMesh.material = paint\nInstancedMesh.count = 1\n"
                            "InstancedMesh.instance.0.0 = inf 0 0 0\nInstancedMesh.instance.0.1 = 0 1 0 0\n"
                            "InstancedMesh.instance.0.2 = 0 0 1 0\nInstancedMesh.instance.0.3 = 0 0 0 1"}) {
        SCOPED_TRACE(bad);
        EXPECT_FALSE(registry.load(world, std::string("[entity.0]\nName.value = mesh\n") + bad));
        EXPECT_TRUE(world.alive(kept));
        EXPECT_EQ(world.entityCount(), 1u);
    }
}

TEST(SceneDocument, SkinsRemapJointsAndRecomputePalettesAndDecalsResolveTextures) {
    animation::ClipNames clips;
    render::ResourceNames names;
    const render::TextureHandle texture{19, 3}, replacement{2, 8};
    names.name(texture, "moss");
    auto registry = sandbox::studioSerializers(clips, &names);
    scene::Scene edit("skin");
    auto& w = edit.world();
    const auto mesh = edit.createEntity("Body");
    const auto joint = edit.createEntity("Hand");
    w.get<scene::Transform>(joint).position.x = 2;
    auto& skin = w.emplace<render::SkinnedMesh>(mesh);
    skin.joints = {joint};
    skin.inverseBindMatrices = {glm::translate(Mat4(1), Vec3(-0.5f, 0, 0))};
    skin.boneMatrices = {Mat4(99)};
    w.emplace<render::Decal>(mesh, texture, Vec4(0.5f), 0.7f, 0.25f, -3, false);
    const auto data = registry.save(w);
    EXPECT_EQ(data.find("99"), std::string::npos);
    names.name(replacement, "moss");
    scene::Scene loaded("target");
    loaded.createEntity("extra");
    auto& dest = loaded.world();
    ASSERT_TRUE(registry.load(dest, data));
    const auto body = loaded.find("Body");
    const auto& restored = dest.get<render::SkinnedMesh>(body);
    ASSERT_EQ(restored.joints.size(), 1u);
    EXPECT_EQ(restored.joints.front(), loaded.find("Hand"));
    EXPECT_EQ(restored.inverseBindMatrices, skin.inverseBindMatrices);
    scene::updateWorldTransforms(dest);
    render::updateSkinnedMeshes(dest);
    ASSERT_EQ(restored.boneMatrices.size(), 1u);
    EXPECT_EQ(restored.boneMatrices.front()[3].x, 1.5f);
    const auto& decal = dest.get<render::Decal>(body);
    EXPECT_EQ(decal.texture, replacement);
    EXPECT_EQ(decal.color, Vec4(0.5f));
    EXPECT_EQ(decal.opacity, 0.7f);
    EXPECT_EQ(decal.fade, 0.25f);
    EXPECT_EQ(decal.sortOrder, -3);
    EXPECT_FALSE(decal.visible);
    names.name(replacement, "renamed");
    const auto invalid = registry.load(dest, data);
    ASSERT_FALSE(invalid);
    EXPECT_NE(invalid.error().message.find("moss"), std::string::npos);
    EXPECT_NE(invalid.error().message.find("Body"), std::string::npos);
    EXPECT_EQ(dest.entityCount(), 3u);
}

TEST(SceneDocument, UnregisteredDataAndInvalidGraphsCannotReplaceAuthoredState) {
    struct CustomBrush {};
    animation::ClipNames clips;
    render::ResourceNames names;
    const auto registry = sandbox::studioSerializers(clips, &names);
    scene::Scene edit("source");
    auto& world = edit.world();
    const auto root = edit.createEntity("Terrain");
    world.emplace<CustomBrush>(root);
    const auto check = registry.checkCoverage(world);
    ASSERT_FALSE(check);
    EXPECT_NE(check.error().message.find("CustomBrush"), std::string::npos);
    EXPECT_NE(check.error().message.find("Terrain"), std::string::npos);
    sandbox::TransformEditor editor;
    EXPECT_FALSE(editor.erase(world, root, registry));
    EXPECT_TRUE(world.has<CustomBrush>(root));
    world.emplace<scene::Transient>(root);
    EXPECT_TRUE(registry.checkCoverage(world));
    EXPECT_EQ(registry.save(world), "# phi scene\n");
    for (const auto* bad : {"Parent.entity = 0", "Parent.entity = 1\n[entity.1]\nParent.entity = 0",
                            "Parent.entity = 42", "Parent.entity =", "FutureComponent.extra = true",
                            "Transform.position = nan 0 0", "SkinnedMesh.count = 1\nSkinnedMesh.joint.0 = 8"}) {
        SCOPED_TRACE(bad);
        EXPECT_FALSE(registry.load(world, std::string("[entity.0]\n") + bad));
        EXPECT_TRUE(world.has<CustomBrush>(root));
        EXPECT_EQ(world.entityCount(), 1u);
    }
}

TEST(SceneDocument, CannotOverwriteAFileFromANewerEditor) {
    animation::ClipNames clips;
    const auto registry = sandbox::studioSerializers(clips, nullptr);
    scene::Scene level("valid");
    level.world().emplace<render::Camera>(level.createEntity("Camera"));
    const auto path = std::filesystem::temp_directory_path() /
        std::format("phi-future-{}.ini", std::chrono::steady_clock::now().time_since_epoch().count());
    const auto compatible = registry.save(level.world());
    const auto future = compatible + "NewFeature.field = keep\n";
    ASSERT_TRUE(fs::writeBinaryFile(path, future.data(), future.size()));
    EXPECT_FALSE(sandbox::saveSceneFile(path, registry, compatible, false));
    const auto unchanged = fs::readTextFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged, future);
}

TEST(SceneDocument, ExplicitRolesResolveDuplicateLabelsAndRejectDuplicateIds) {
    animation::ClipNames clips;
    const auto registry = sandbox::studioSerializers(clips, nullptr);
    scene::Scene edit("edit");
    auto& w = edit.world();
    const auto navigation = edit.createEntity("Eye");
    const auto game = edit.createEntity("Eye");
    const auto lens = edit.createEntity("Fog");
    w.emplace<render::Camera>(navigation);
    w.emplace<render::Camera>(game).primary = false;
    w.emplace<render::PostProcessVolume>(lens);
    w.emplace<render::PostProcessVolume>(edit.createEntity("Fog"));
    sandbox::identifyMissing(w);
    w.get<sandbox::Identity>(navigation).role = "navigation";
    w.get<sandbox::Identity>(game).role = "game";
    w.get<sandbox::Identity>(lens).role = "lens";
    ASSERT_TRUE(sandbox::validateScene(registry, registry.save(w), true));
    scene::Scene copy("copy");
    copy.createEntity("unrelated");
    ASSERT_TRUE(registry.load(copy.world(), registry.save(w)));
    EXPECT_EQ(copy.world().get<sandbox::Identity>(sandbox::cameraFor(copy, true)).id,
              w.get<sandbox::Identity>(game).id);
    EXPECT_NE(sandbox::cameraFor(copy, true), sandbox::cameraFor(copy, false));
    w.get<sandbox::Identity>(game).id = w.get<sandbox::Identity>(lens).id;
    EXPECT_FALSE(sandbox::validateScene(registry, registry.save(w), true));
}

TEST(SceneDocument, DuplicateRigOwnsItsJointsAndRejectsRemovingAReferencedBone) {
    animation::ClipNames clips;
    render::ResourceNames names;
    const auto registry = sandbox::studioSerializers(clips, &names);
    scene::Scene level("rig");
    auto& w = level.world();
    const auto rig = level.createEntity("rig");
    const auto bone = level.createEntity("bone");
    ASSERT_TRUE(scene::setParent(w, bone, rig));
    w.emplace<render::SkinnedMesh>(rig).joints.push_back(bone);
    sandbox::identifyMissing(w);
    sandbox::TransformEditor history;
    const auto copy = history.duplicate(w, rig, registry);
    ASSERT_TRUE(copy);
    const auto duplicateBone = w.get<render::SkinnedMesh>(*copy).joints.at(0);
    EXPECT_NE(duplicateBone, bone);
    EXPECT_EQ(w.get<scene::Parent>(duplicateBone).entity, *copy);
    EXPECT_TRUE(sandbox::validateIdentities(w));
    EXPECT_FALSE(history.erase(w, duplicateBone, registry));
    EXPECT_TRUE(w.alive(duplicateBone));
    EXPECT_TRUE(history.undo(w, &registry));
    EXPECT_FALSE(w.alive(duplicateBone));
    EXPECT_TRUE(w.alive(bone));
    ASSERT_TRUE(history.redo(w, &registry));
    const auto restored = history.affected();
    const auto joint = w.get<render::SkinnedMesh>(restored).joints.at(0);
    EXPECT_EQ(w.get<scene::Parent>(joint).entity, restored);
    EXPECT_NE(joint, bone);
}
