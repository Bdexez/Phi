#include <phi/core/FileSystem.hpp>
#include <phi/scene/SaveGame.hpp>
#include <phi/scene/Scene.hpp>

#include <gtest/gtest.h>

#include <fstream>

using namespace phi;
using namespace phi::scene;

TEST(SaveGame, RoundTripsWorldMetadataAndDetectsCorruption) {
    const std::filesystem::path saveDir =
        std::filesystem::temp_directory_path() / "phi_tests_savegame_dir";
    std::error_code ec;
    std::filesystem::remove_all(saveDir, ec);

    ComponentSerializers serializers = ComponentSerializers::withSceneComponents();
    SaveGameManager saves(saveDir);

    Scene level("citadel");
    const ecs::Entity hero = level.createEntity("Hero");
    level.world().get<Transform>(hero).position = Vec3(12.0f, 3.0f, -7.0f);
    const ecs::Entity shield = level.createEntity("Shield");
    ASSERT_TRUE(setParent(level.world(), shield, hero).has_value());

    SaveMetadata meta;
    meta.version = 2;
    meta.levelName = "citadel";
    meta.playTimeSeconds = 1842.5;
    meta.customFields["chapter"] = "Act II";

    const json::Object custom = {
        {"gold", 450.0},
        {"hardcore", true},
    };

    ASSERT_TRUE(saves.saveWorldToSlot("slot_01", level.world(), serializers, meta, json::Value(custom)).has_value());
    EXPECT_TRUE(saves.doesSlotExist("slot_01"));
    EXPECT_EQ(saves.listSlots(), (std::vector<std::string>{"slot_01"}));

    // Path traversal slot names are rejected.
    EXPECT_FALSE(saves.saveToSlot("../escape", SaveArchive{}).has_value());

    // Load into a fresh world containing a stale entity (cleared cleanly on load).
    Scene loaded("loaded");
    (void)loaded.createEntity("StaleEntity");
    const auto restored = saves.loadWorldFromSlot("slot_01", loaded.world(), serializers, true);
    ASSERT_TRUE(restored.has_value()) << restored.error().message;
    EXPECT_EQ(restored->metadata.version, 2u);
    EXPECT_EQ(restored->metadata.levelName, "citadel");
    EXPECT_DOUBLE_EQ(restored->metadata.playTimeSeconds, 1842.5);
    EXPECT_EQ(restored->metadata.customFields.at("chapter"), "Act II");
    EXPECT_DOUBLE_EQ(restored->customData["gold"].asNumber(), 450.0);
    EXPECT_TRUE(restored->customData["hardcore"].asBool());

    EXPECT_FALSE(loaded.find("StaleEntity").valid());
    const ecs::Entity loadedHero = loaded.find("Hero");
    ASSERT_TRUE(loadedHero.valid());
    EXPECT_EQ(loaded.world().get<Transform>(loadedHero).position, Vec3(12.0f, 3.0f, -7.0f));
    EXPECT_EQ(children(loaded.world(), loadedHero).size(), 1u);

    // Tamper with the saved file on disk: checksum verification must reject it!
    const std::filesystem::path filePath = saveDir / "slot_01.phisave";
    auto raw = fs::readTextFile(filePath);
    ASSERT_TRUE(raw.has_value());
    const usize pos = raw->find("450");
    ASSERT_NE(pos, std::string::npos);
    (*raw)[pos] = '9';  // tamper gold 450 -> 950
    {
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        out.write(raw->data(), static_cast<std::streamsize>(raw->size()));
    }

    const auto tampered = saves.loadFromSlot("slot_01");
    EXPECT_FALSE(tampered.has_value());
    EXPECT_NE(tampered.error().message.find("checksum"), std::string::npos);

    EXPECT_TRUE(saves.deleteSlot("slot_01"));
    EXPECT_FALSE(saves.doesSlotExist("slot_01"));
    std::filesystem::remove_all(saveDir, ec);
}
