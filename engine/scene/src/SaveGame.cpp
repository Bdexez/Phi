#include <phi/scene/SaveGame.hpp>

#include <phi/core/FileSystem.hpp>

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>

namespace phi::scene {
namespace {

constexpr std::string_view kExtension = ".phisave";

u64 fnv1a64(std::string_view text) {
    u64 hash = 14695981039346656037ull;
    for (const char c : text) {
        hash ^= static_cast<u8>(c);
        hash *= 1099511628211ull;
    }
    return hash;
}

std::string formatHex64(u64 value) {
    return std::format("{:016x}", value);
}

bool isValidSlotName(std::string_view name) {
    if (name.empty() || name.size() > 128) {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

u64 currentUtcTimestamp() {
    const auto now = std::chrono::system_clock::now();
    return static_cast<u64>(
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count());
}

Result<> writeStringToFile(const std::filesystem::path& path, std::string_view content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail("SaveGame: failed to open '{}' for writing", path.string());
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    if (!out) {
        return fail("SaveGame: failed writing '{}'", path.string());
    }
    return {};
}

json::Value buildPayloadObject(const SaveArchive& archive, std::string_view slotName) {
    json::Object customFields;
    customFields.reserve(archive.metadata.customFields.size());
    for (const auto& [k, v] : archive.metadata.customFields) {
        customFields.emplace_back(k, json::Value(v));
    }
    json::Object meta = {
        {"version", static_cast<f64>(archive.metadata.version)},
        {"slotName", archive.metadata.slotName.empty() ? std::string(slotName) : archive.metadata.slotName},
        {"levelName", archive.metadata.levelName},
        {"timestampUtc",
         static_cast<f64>(archive.metadata.timestampUtc != 0 ? archive.metadata.timestampUtc
                                                             : currentUtcTimestamp())},
        {"playTimeSeconds", archive.metadata.playTimeSeconds},
        {"customFields", json::Value(std::move(customFields))},
    };
    json::Object payload = {
        {"metadata", json::Value(std::move(meta))},
        {"worldData", archive.worldData},
        {"customData", archive.customData},
    };
    return json::Value(std::move(payload));
}

}  // namespace

Result<std::filesystem::path> SaveGameManager::resolveSlotPath(std::string_view slotName) const {
    if (!isValidSlotName(slotName)) {
        return fail("SaveGame: invalid slot name '{}' (use only letters, digits, '_', '-')", slotName);
    }
    return directory_ / (std::string(slotName) + std::string(kExtension));
}

Result<> SaveGameManager::saveToSlot(std::string_view slotName, const SaveArchive& archive) const {
    const auto path = resolveSlotPath(slotName);
    if (!path) {
        return std::unexpected(path.error());
    }
    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    if (ec) {
        return fail("SaveGame: failed to create directory '{}': {}", directory_.string(), ec.message());
    }

    const json::Value payload = buildPayloadObject(archive, slotName);
    const std::string canonicalPayload = json::write(payload);
    const std::string checksum = formatHex64(fnv1a64(canonicalPayload));

    json::Object envelope = {
        {"format", "phi_save_v1"},
        {"checksum", checksum},
        {"payload", payload},
    };
    const std::string serialized = json::write(json::Value(std::move(envelope)));

    // Atomic write: write to temp file, then replace target slot.
    std::filesystem::path tempPath = *path;
    tempPath += ".tmp";
    if (const auto written = writeStringToFile(tempPath, serialized); !written) {
        return written;
    }
    std::filesystem::rename(tempPath, *path, ec);
    if (ec) {
        std::filesystem::remove(tempPath, ec);
        return fail("SaveGame: atomic rename failed for '{}': {}", path->string(), ec.message());
    }
    return {};
}

Result<SaveArchive> SaveGameManager::loadFromSlot(std::string_view slotName) const {
    const auto path = resolveSlotPath(slotName);
    if (!path) {
        return std::unexpected(path.error());
    }
    const auto text = fs::readTextFile(*path);
    if (!text) {
        return std::unexpected(text.error());
    }
    const auto parsed = json::parse(*text);
    if (!parsed || !parsed->isObject()) {
        return fail("SaveGame: slot '{}' is not valid JSON", slotName);
    }
    const json::Value& root = *parsed;
    if (root["format"].asString() != "phi_save_v1") {
        return fail("SaveGame: slot '{}' has unsupported format '{}'", slotName, root["format"].asString());
    }
    const json::Value* payload = root.find("payload");
    if (payload == nullptr || !payload->isObject()) {
        return fail("SaveGame: slot '{}' is missing payload", slotName);
    }
    const std::string expectedChecksum(root["checksum"].asString());
    const std::string actualChecksum = formatHex64(fnv1a64(json::write(*payload)));
    if (expectedChecksum != actualChecksum) {
        return fail("SaveGame: slot '{}' failed checksum verification (corrupted save data)", slotName);
    }

    SaveArchive out;
    const json::Value& meta = (*payload)["metadata"];
    if (meta.isObject()) {
        out.metadata.version = static_cast<u32>(std::max(meta["version"].asNumber(1.0), 0.0));
        out.metadata.slotName = std::string(meta["slotName"].asString(slotName));
        out.metadata.levelName = std::string(meta["levelName"].asString());
        out.metadata.timestampUtc = static_cast<u64>(std::max(meta["timestampUtc"].asNumber(0.0), 0.0));
        out.metadata.playTimeSeconds = meta["playTimeSeconds"].asNumber(0.0);
        if (const json::Value* fields = meta.find("customFields"); fields != nullptr && fields->isObject()) {
            for (const auto& [k, v] : fields->asObject()) {
                out.metadata.customFields[k] = std::string(v.asString());
            }
        }
    }
    out.worldData = std::string((*payload)["worldData"].asString());
    if (const json::Value* custom = payload->find("customData")) {
        out.customData = *custom;
    }
    return out;
}

Result<> SaveGameManager::saveWorldToSlot(std::string_view slotName, const ecs::World& world,
                                          const ComponentSerializers& serializers,
                                          SaveMetadata metadata, json::Value customData) const {
    SaveArchive archive;
    archive.metadata = std::move(metadata);
    if (archive.metadata.slotName.empty()) {
        archive.metadata.slotName = std::string(slotName);
    }
    archive.worldData = serializers.save(world);
    archive.customData = std::move(customData);
    return saveToSlot(slotName, archive);
}

Result<SaveArchive> SaveGameManager::loadWorldFromSlot(std::string_view slotName, ecs::World& world,
                                                       const ComponentSerializers& serializers,
                                                       bool clearWorldFirst) const {
    auto archive = loadFromSlot(slotName);
    if (!archive) {
        return std::unexpected(archive.error());
    }
    if (clearWorldFirst) {
        std::vector<ecs::Entity> existing;
        for (u32 slot = 0; slot < world.slotCount(); ++slot) {
            const ecs::Entity e = world.entityAt(slot);
            if (world.alive(e)) {
                existing.push_back(e);
            }
        }
        for (const ecs::Entity e : existing) {
            world.destroy(e);
        }
    }
    if (!archive->worldData.empty()) {
        if (const auto loaded = serializers.load(world, archive->worldData); !loaded) {
            return std::unexpected(loaded.error());
        }
    }
    return archive;
}

bool SaveGameManager::doesSlotExist(std::string_view slotName) const {
    const auto path = resolveSlotPath(slotName);
    if (!path) {
        return false;
    }
    std::error_code ec;
    return std::filesystem::is_regular_file(*path, ec);
}

bool SaveGameManager::deleteSlot(std::string_view slotName) const {
    const auto path = resolveSlotPath(slotName);
    if (!path) {
        return false;
    }
    std::error_code ec;
    return std::filesystem::remove(*path, ec);
}

std::vector<std::string> SaveGameManager::listSlots() const {
    std::vector<std::string> slots;
    std::error_code ec;
    if (!std::filesystem::is_directory(directory_, ec)) {
        return slots;
    }
    for (const auto& entry : std::filesystem::directory_iterator(directory_, ec)) {
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        const std::string filename = entry.path().filename().string();
        if (filename.size() > kExtension.size() && filename.ends_with(kExtension)) {
            slots.push_back(filename.substr(0, filename.size() - kExtension.size()));
        }
    }
    std::sort(slots.begin(), slots.end());
    return slots;
}

}  // namespace phi::scene
