#pragma once

#include <phi/core/Json.hpp>
#include <phi/core/Result.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/Serialization.hpp>

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace phi::scene {

/// Descriptive header stored alongside every save slot (UE5 USaveGame metadata).
struct SaveMetadata {
    u32 version = 1;
    std::string slotName;
    std::string levelName;
    u64 timestampUtc = 0;
    f64 playTimeSeconds = 0.0;
    std::map<std::string, std::string, std::less<>> customFields;
};

/// Complete save payload containing metadata, optional serialized ECS world
/// text, and arbitrary structured JSON game state.
struct SaveArchive {
    SaveMetadata metadata;
    std::string worldData;
    json::Value customData;
};

/// UE5-inspired SaveGame slot manager (UGameplayStatics::SaveGameToSlot pattern).
/// Writes save slots atomically (temp file + rename) with a 64-bit FNV-1a
/// integrity checksum and strict slot-name validation.
class SaveGameManager {
public:
    explicit SaveGameManager(std::filesystem::path saveDirectory)
        : directory_(std::move(saveDirectory)) {}

    [[nodiscard]] const std::filesystem::path& directory() const { return directory_; }

    /// Writes `archive` atomically to `<directory>/<slotName>.phisave`.
    Result<> saveToSlot(std::string_view slotName, const SaveArchive& archive) const;

    /// Loads and checksum-verifies `<directory>/<slotName>.phisave`.
    [[nodiscard]] Result<SaveArchive> loadFromSlot(std::string_view slotName) const;

    /// Serializes `world` via `serializers` and saves it atomically to `slotName`.
    Result<> saveWorldToSlot(std::string_view slotName, const ecs::World& world,
                             const ComponentSerializers& serializers, SaveMetadata metadata = {},
                             json::Value customData = {}) const;

    /// Loads `slotName` and populates `world` via `serializers`. When
    /// `clearWorldFirst` is true, existing entities in `world` are destroyed
    /// before loading (only after the save file parses and passes checksum!).
    [[nodiscard]] Result<SaveArchive> loadWorldFromSlot(std::string_view slotName, ecs::World& world,
                                                        const ComponentSerializers& serializers,
                                                        bool clearWorldFirst = true) const;

    [[nodiscard]] bool doesSlotExist(std::string_view slotName) const;
    bool deleteSlot(std::string_view slotName) const;
    [[nodiscard]] std::vector<std::string> listSlots() const;

private:
    [[nodiscard]] Result<std::filesystem::path> resolveSlotPath(std::string_view slotName) const;

    std::filesystem::path directory_;
};

}  // namespace phi::scene
