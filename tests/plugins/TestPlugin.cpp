#include "plugins/TestService.hpp"

#include <phi/core/Engine.hpp>
#include <phi/core/Module.hpp>
#include <phi/scene/Scene.hpp>

#include <memory>

namespace phi::tests {
namespace {

/// A component only this plugin knows: its pool, and the code that destroys
/// it, live in the plugin's library.
struct PluginOnlyComponent {
    int value = 0;
};

class TestService final : public ITestService {
public:
    [[nodiscard]] int answer() const override { return 42; }
    [[nodiscard]] int pingsReceived() const override { return pings; }
    [[nodiscard]] int updatesRun() const override { return updates; }

    int pings = 0;
    int updates = 0;
};

class TestPluginModule final : public IModule {
public:
    [[nodiscard]] ModuleInfo info() const override {
        return ModuleInfo{
            .name = PHI_MODULE_NAME_STRING,
            .description = "Module used by the engine tests",
            .provides = {"test_capability"},
            .dependencies = {},
            .after = {},
        };
    }

    Result<> onInit(Engine& engine) override {
        if (engine.config().getBool("test_plugin.fail_init", false)) {
            return fail("failure requested by configuration");
        }

        service_ = std::make_shared<TestService>();
        engine.services().provide<ITestService>(service_);

        // Answer every ping with a pong carrying twice the value.
        pingSubscription_ = engine.events().subscribe<TestPing>(
            [this, &engine](const TestPing& ping) {
                ++service_->pings;
                engine.events().publish(TestPong{ping.value * 2});
            });

        updateTask_ = ScopedTask(engine.scheduler(),
                                 engine.scheduler().add(Phase::Update, "test_plugin.update",
                                                        [this, &engine](const FrameTime&) {
                                                            ++service_->updates;
                                                            touchActiveWorld(engine);
                                                        }));
        return {};
    }

    void onShutdown(Engine& engine) override {
        updateTask_.reset();
        pingSubscription_.reset();
        engine.services().remove<ITestService>();
        service_.reset();
    }

private:
    /// With `test_plugin.touch_world`, gives an entity of the active scene a
    /// component of the plugin's own type, as a renderer or gameplay module
    /// does when it first looks at a component type nobody used yet.
    static void touchActiveWorld(Engine& engine) {
        if (!engine.config().getBool("test_plugin.touch_world", false)) {
            return;
        }
        auto* scenes = engine.services().tryGet<scene::SceneManager>();
        scene::Scene* active = scenes != nullptr ? scenes->active() : nullptr;
        if (active == nullptr) {
            return;
        }
        const ecs::Entity entity = active->createEntity("plugin entity");
        active->world().emplace<PluginOnlyComponent>(entity, PluginOnlyComponent{7});
    }

    std::shared_ptr<TestService> service_;
    Subscription pingSubscription_;
    ScopedTask updateTask_;
};

}  // namespace
}  // namespace phi::tests

PHI_DEFINE_MODULE(phi::tests::TestPluginModule)
