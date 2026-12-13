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
    const auto cameras = scratch.findAll("Camera");
    if (cameras.size() != 1 ||
        !scratch.world().has<scene::Transform, scene::WorldTransform, render::Camera>(cameras.front())) {
        return fail("expected one complete Camera");
    }
    if (studio && !LensEditor{}.bind(scratch)) {
        return fail("expected one Studio lens volume");
    }
    return {};
}

Result<> saveSceneFile(const std::filesystem::path& path, const scene::ComponentSerializers& serializers,
                       std::string_view text, bool studio) {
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
