#include "Browser.hpp"

#include <phi/core/Log.hpp>
#include <phi/platform/TextInput.hpp>

#include <algorithm>

namespace sandbox {
using namespace phi;

void Browser::start(Engine& engine) {
    visible_ = engine.config().getBool("studio.browser", false);
    text_ = engine.events().subscribe<platform::TextInput>([this](const platform::TextInput& event) {
        if (typing_ && event.codepoint >= 32 && event.codepoint <= 126 && path_.size() < 240) {
            path_ += static_cast<char>(event.codepoint);
        }
    });
}

void Browser::message(const Result<>& result) {
    status_ = result ? "Done" : result.error().message;
    if (!result) log::warn("project", "{}", status_);
}

bool Browser::draw(Engine& engine, Project& project, scene::Scene& level, const platform::InputState& input,
                   ecs::Entity& selected, TransformEditor& history, const Vec3& position) {
    const bool consumed = typing_;
    if (typing_) {
        if (input.keyPressed(platform::Key::Backspace) && !path_.empty()) path_.pop_back();
        if (input.keyPressed(platform::Key::Enter) || input.keyPressed(platform::Key::Escape)) typing_ = false;
    } else if (input.keyPressed(platform::Key::M)) {
        visible_ = !visible_;
        ui_ = {};
    }
    auto* debug = engine.services().tryGet<render::DebugDraw>();
    if (!visible_ || !debug) return false;
    auto& world = level.world();
    ui_.begin(ui::fromInputState(input), *debug);
    ui_.panel("PROJECT   M", {314, 88}, 288);
    std::vector<std::string> ids;
    for (const auto& [key, value] : project.catalog().entries()) {
        if (key.starts_with("assets.")) ids.push_back(key.substr(7));
    }
    if (!ids.empty()) {
        auto it = std::ranges::find(ids, id_);
        if (it == ids.end()) it = ids.begin();
        if (ui_.button("Next asset   " + *it)) {
            ++it;
            if (it == ids.end()) it = ids.begin();
        }
        id_ = *it;
        ui_.label(project.catalog().getString("assets." + id_).substr(0, 32));
        if (ui_.button("Place in front of camera")) {
            auto result = project.place(level, id_, position);
            if (result) {
                selected = *result;
                history.created(world, selected);
                status_ = "Placed - F5 to save";
            } else message(std::unexpected(result.error()));
        }
    }
    if (ui_.button(typing_ ? "Finish typing" : "Enter path or name")) typing_ = !typing_;
    ui_.label(path_.substr(path_.size() > 31 ? path_.size() - 31 : 0) + (typing_ ? "_" : ""));
    if (ui_.button("Clear text")) path_.clear();
    if (ui_.button("Import file or bundled lamp")) {
        std::filesystem::path source = path_;
        if (path_.empty()) {
            auto resolved = engine.services().get<VirtualFileSystem>().resolve("app:/models/lamp.gltf");
            if (resolved) source = *resolved;
        }
        const auto id = source.stem().string();
        auto imported = project.import(source, id, false);
        message(imported);
        if (imported) {
            id_ = id;
            message(project.publish());
        }
    }
    if (!id_.empty() && ui_.button("Move within Assets")) message(project.move(id_, path_));
    if (auto* name = world.tryGet<scene::Name>(selected); name && world.has<scene::Transform>(selected)) {
        if (ui_.button("Rename selection") && !path_.empty() && path_.front() != ' ' && path_.back() != ' ') {
            history.property(world, selected, [old = name->value](ecs::World& w, ecs::Entity e) mutable {
                auto* label = w.tryGet<scene::Name>(e);
                if (!label) return false;
                old.swap(label->value);
                return true;
            });
            name->value = path_;
        }
    }
    auto* mesh = world.tryGet<render::MeshRenderer>(selected);
    const auto* source = mesh ? project.material(mesh->material) : nullptr;
    if (source) {
        if (current_ != mesh->material) {
            current_ = mesh->material;
            draft_ = *source;
        }
        ui_.slider("Roughness", draft_.roughness, 0, 1);
        ui_.slider("Metallic", draft_.metallic, 0, 1);
        for (int i = 0; i < 3; ++i) {
            ui_.slider(std::format("Color {}", "RGB"[i]), draft_.baseColor[i], 0, 1);
            ui_.slider(std::format("Emission {}", "RGB"[i]), draft_.emissive[i], 0, 10);
        }
        if (ui_.button("Apply to this mesh")) {
            scene::Fields edits;
            if (draft_.roughness != source->roughness) edits["roughness"] = scene::formatField(draft_.roughness);
            if (draft_.metallic != source->metallic) edits["metallic"] = scene::formatField(draft_.metallic);
            if (draft_.baseColor != source->baseColor) edits["color"] = scene::formatField(draft_.baseColor);
            if (draft_.emissive != source->emissive) edits["emission"] = scene::formatField(draft_.emissive);
            if (!edits.empty()) {
                auto local = project.variant(current_, edits);
                if (local) {
                    history.property(world, selected, [old = current_](ecs::World& w, ecs::Entity e) mutable {
                        auto* surface = w.tryGet<render::MeshRenderer>(e);
                        if (!surface) return false;
                        std::swap(surface->material, old);
                        return true;
                    });
                    mesh->material = *local;
                    status_ = "Local material - F5 to save";
                } else message(std::unexpected(local.error()));
            }
        }
    } else ui_.label("Select an imported surface");
    ui_.label(status_.substr(0, 32));
    ui_.endPanel();
    ui_.end();
    return consumed || typing_;
}
}  // namespace sandbox
