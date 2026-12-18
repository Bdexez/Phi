// Benchmark: renders a grid of cubes offscreen and reports where frame time
// goes, to compare engine changes on equal terms.
//
//   ./benchmark                                  10,000 cubes, Vulkan
//   ./benchmark --set bench.entities=50000
//   ./benchmark --modules window_null,rhi_null,renderer_forward   CPU side only
//
// Configuration:
//   bench.instanced  one InstancedMesh per material instead of one MeshRenderer per cube
//   bench.entities   cubes (default 10000)
//   bench.materials  distinct materials among them (default 4)
//   bench.warmup     frames run before measuring (default 30)
//   bench.frames     frames measured after the warm-up (default 200)
//   bench.model      a .gltf / .glb file imported on the first measured
//                    frame, as a level places one: reports the longest
//                    frame (how long the application stops responding)
//                    and the time until the model is drawn
//
// Rendering features are those of the renderer configuration, so e.g.
// --set renderer.shadows=false measures without shadows.

#include <phi/app/Application.hpp>
#include <phi/core/Log.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <vector>

namespace {

using namespace phi;

class Benchmark final : public app::Application {
protected:
    void onConfigure(Config& config) override {
        config.set("engine.modules", "window_null,rhi_vulkan,renderer_forward");
        config.set("renderer.vsync", "false");
        config.set("engine.forced_delta", "0.016");  // same simulated time every run
    }

    Result<> onStart() override {
        const Config& config = engine().config();
        entities_ = static_cast<u32>(std::max<i64>(config.getInt("bench.entities", 10000), 1));
        warmup_ = static_cast<u64>(std::max<i64>(config.getInt("bench.warmup", 30), 0));
        measured_ = static_cast<u64>(std::max<i64>(config.getInt("bench.frames", 200), 1));

        instanced_ = config.getBool("bench.instanced", false);
        engine().scheduler().add(Phase::BeginFrame, "bench.start", [this](const FrameTime& time) {
            if (time.frame == warmup_) {
                engine().scheduler().resetStats();
            }
            start_ = Clock::now();
        });
        engine().scheduler().add(Phase::EndFrame, "bench.sample", [this](const FrameTime& time) {
            if (time.frame < warmup_) {
                return;
            }
            wall_.push_back(std::chrono::duration<f64, std::milli>(Clock::now() - start_).count());
            const auto* device = engine().services().tryGet<rhi::IDevice>();
            // Vulkan reads timestamps when the frame slot is reused. Drop
            // warm-up results and report the actual number available.
            if (device && time.frame - warmup_ >= device->framesInFlight()) {
                for (const auto& timing : device->lastGpuTimings()) {
                    if (timing.depth == 0 && timing.name == "frame") {
                        gpu_.push_back(timing.milliseconds);
                    } else if (timing.name == "ssao") {
                        ssao_.push_back(timing.milliseconds);
                    } else if (timing.name == "ssao.raw") {
                        raw_.push_back(timing.milliseconds);
                    } else if (timing.name == "ssao.bilateral") {
                        blur_.push_back(timing.milliseconds);
                    }
                }
            }
        });

        ecs::World& world = scene().world();
        // Square grid in the XY plane, seen from far enough to fit.
        const u32 side = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(entities_))));
        const ecs::Entity camera = scene().createEntity("Camera");
        world.emplace<render::Camera>(camera).farPlane = static_cast<f32>(side) * 4.0f;
        world.get<scene::Transform>(camera).position = Vec3(0.0f, 0.0f, static_cast<f32>(side) * 1.2f);
        const ecs::Entity sun = scene().createEntity("Sun");
        world.emplace<render::DirectionalLight>(sun);

        if (!engine().services().has<render::IRenderer>()) {
            return {};  // simulation only
        }
        const render::MeshHandle cube = renderer().createMesh(assets::makeCube(0.8f));
        std::vector<render::MaterialHandle> materials;
        const u32 materialCount = static_cast<u32>(std::max<i64>(engine().config().getInt("bench.materials", 4), 1));
        for (u32 i = 0; i < materialCount; ++i) {
            render::MaterialDesc desc;
            desc.baseColor = Vec4(static_cast<f32>(i + 1) / static_cast<f32>(materialCount), 0.5f, 0.7f, 1.0f);
            materials.push_back(renderer().createMaterial(desc));
        }
        std::vector<ecs::Entity> batches;
        if (instanced_) {
            for (const auto material : materials) {
                const auto entity = scene().createEntity("batch");
                auto& batch = world.emplace<render::InstancedMesh>(entity);
                batch.mesh = cube;
                batch.material = material;
                batch.instances.reserve(entities_ / materialCount + 1);
                batches.push_back(entity);
            }
        }
        for (u32 i = 0; i < entities_; ++i) {
            const Vec3 position =
                Vec3(static_cast<f32>(i % side) - static_cast<f32>(side) * 0.5f,
                     static_cast<f32>(i / side) - static_cast<f32>(side) * 0.5f, 0.0f);
            const auto slot = i % materials.size();
            if (instanced_) {
                world.get<render::InstancedMesh>(batches[slot]).instances.push_back(glm::translate(Mat4(1.0f), position));
            } else {
                const auto entity = scene().createEntity("cube");
                world.get<scene::Transform>(entity).position = position;
                world.emplace<render::MeshRenderer>(entity, cube, materials[slot]);
            }
        }
        return {};
    }

    void onUpdate(const FrameTime& time) override {
        const auto now = Clock::now();
        if (time.frame > warmup_) {
            frameMs_.push_back(std::chrono::duration<f64, std::milli>(now - lastFrame_).count());
        }
        lastFrame_ = now;
        if (time.frame == warmup_) {
            importModel();
        }
        watchImport();
        if (time.frame + 1 == warmup_ + measured_) {
            engine().requestExit();  // after this frame
        }
    }

    /// Places bench.model in the scene as a level does: imported in the
    /// background by the application's model library.
    void importModel() {
        const std::string path = engine().config().getString("bench.model");
        if (path.empty() || models() == nullptr) {
            return;
        }
        const ecs::Entity entity = scene().createEntity("Imported model");
        scene().world().emplace<render::ModelInstance>(entity, std::filesystem::absolute(path).string());
        world_ = &scene().world();
        model_ = entity;
        importStart_ = Clock::now();
        imported_ = true;
    }

    /// When the model's nodes appeared: the time until it is drawn.
    void watchImport() {
        if (!imported_ || visibleMs_ >= 0.0) {
            return;
        }
        if (const auto* parts = world_->tryGet<render::ModelInstanceParts>(model_); parts != nullptr) {
            visibleMs_ = std::chrono::duration<f64, std::milli>(Clock::now() - importStart_).count();
            visibleFrames_ = frameMs_.size();
        }
    }

    static void report(const char* label, std::vector<f64>& samples) {
        if (samples.empty()) {
            log::info("bench", "{} unavailable", label);
            return;
        }
        std::ranges::sort(samples);
        const auto quantile = [&](f64 q) {
            const auto index = q * static_cast<f64>(samples.size() - 1);
            return std::lerp(samples[static_cast<usize>(index)], samples[static_cast<usize>(std::ceil(index))],
                             index - std::floor(index));
        };
        log::info("bench", "{} n={} median={:.3f} p95={:.3f} p99={:.3f} ms",
                  label, samples.size(), quantile(0.5), quantile(0.95), quantile(0.99));
    }

    void onStop() override {
        log::info("bench", "{} cubes, {}, {} frames measured after {} of warm-up", entities_,
                  instanced_ ? "InstancedMesh" : "MeshRenderer", wall_.size(), warmup_);
        report("wall", wall_);
        report("GPU timestamps", gpu_);
        if (!ssao_.empty()) {
            report("GPU ssao", ssao_);
        }
        if (!raw_.empty()) {
            report("GPU ssao.raw", raw_);
            report("GPU ssao.bilateral", blur_);
        }
        if (imported_) {
            // Frame k is the time from update k-1 to update k: the import
            // happened during the first measured frame's update.
            const f64 longest = frameMs_.empty() ? 0.0 : *std::ranges::max_element(frameMs_);
            std::vector<f64> sorted = frameMs_;
            std::ranges::sort(sorted);
            const f64 median = sorted.empty() ? 0.0 : sorted[sorted.size() / 2];
            log::info("bench", "import: longest frame {:.1f} ms (median {:.2f} ms); drawn after {:.1f} ms ({} frames)",
                      longest, median, visibleMs_, visibleFrames_);
        }
        for (const TaskStats& task : engine().scheduler().taskStats()) {
            log::info("bench", "  {:<32} {:>8.3f} ms", task.name, task.averageMs);
        }
        if (const auto* device = engine().services().tryGet<rhi::IDevice>()) {
            const auto info = device->info();
            if (engine().services().has<render::IRenderer>()) {
                const auto size = renderer().renderExtent();
                log::info("bench", "{} {} {}x{} validation={}", info.backend, info.deviceName,
                          size.width, size.height, info.validationEnabled);
            }
            const auto counts = device->resourceCounts();
            log::info("bench", "  live: {} buffers, {} textures, {} bind groups, {} releases pending",
                      counts.buffers, counts.textures, counts.bindGroups, counts.pendingReleases);
            const rhi::FrameStats stats = device->lastFrameStats();
            log::info("bench", "  last frame: {} draws, {} instances, {} triangles", stats.drawCalls,
                      stats.instances, stats.triangles);
        }
    }

private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point start_;
    std::vector<f64> wall_, gpu_, ssao_, raw_, blur_;
    bool instanced_ = false;
    u32 entities_ = 0;
    u64 warmup_ = 0;
    u64 measured_ = 0;
    std::chrono::steady_clock::time_point lastFrame_;
    std::vector<f64> frameMs_;
    bool imported_ = false;
    ecs::World* world_ = nullptr;
    ecs::Entity model_;
    std::chrono::steady_clock::time_point importStart_;
    f64 visibleMs_ = -1.0;
    usize visibleFrames_ = 0;
};

}  // namespace

PHI_MAIN(Benchmark)
