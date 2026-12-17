#include "SceneDocument.hpp"

#include "LensEditor.hpp"

#include <phi/core/FileSystem.hpp>

#include <chrono>
#include <fstream>

namespace sandbox {

using namespace phi;

Result<> validateScene(const scene::ComponentSerializers& serializers, std::string_view text, bool studio) {
    scene::Scene scratch("validation");
    if (const auto loaded = serializers.load(scratch.world(), text); !loaded) {
        return std::unexpected(loaded.error());
    }
    if (auto result = validateIdentities(scratch.world()); !result) return result;
    for (bool play : {false, true}) {
        const auto camera = cameraFor(scratch, play);
        if (!scratch.world().has<scene::Transform, scene::WorldTransform, render::Camera>(camera)) {
            return fail("expected a complete {} camera", play ? "game" : "navigation");
        }
    }
    if (studio && !LensEditor{}.bind(scratch)) {
        return fail("missing or ambiguous lens volume");
    }
    return {};
}

Result<> saveSceneFile(const std::filesystem::path& path, const scene::ComponentSerializers& serializers,
                       std::string_view text, bool studio) {
    // A user may press Save after a failed Open, or a newer editor may have
    // written the file since it was opened. Never overwrite an unreadable scene.
    std::error_code status;
    if (std::filesystem::exists(path, status)) {
        if (!std::filesystem::is_regular_file(path, status)) return fail("expected a scene file");
        const auto previous = fs::readTextFile(path);
        if (!previous) return std::unexpected(previous.error());
        if (auto result = validateScene(serializers, *previous, studio); !result) {
            return fail("refusing to overwrite '{}': {}", path.string(), result.error().message);
        }
    }
    if (status) return fail("cannot inspect '{}': {}", path.string(), status.message());
    auto temp = path;
    temp += std::format(".{}.tmp", std::chrono::steady_clock::now().time_since_epoch().count());
    std::ofstream output(temp, std::ios::binary | std::ios::noreplace);
    if (!output) {
        return fail("cannot create temporary file for '{}'", path.string());
    }
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            if (!path.empty()) {
                std::error_code ignored;
                std::filesystem::remove(path, ignored);
            }
        }
    } cleanup{temp};
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    if (!output) {
        return fail("cannot finish writing '{}'", temp.string());
    }
    const auto written = fs::readTextFile(temp);
    if (!written || *written != text) {
        return fail("could not verify '{}'", temp.string());
    }
    if (const auto checked = validateScene(serializers, *written, studio); !checked) {
        return checked;
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        return fail("cannot replace '{}': {}", path.string(), ec.message());
    }
    cleanup.path.clear();
    return {};
}

}  // namespace sandbox
