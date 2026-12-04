#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/World.hpp>
#include <phi/editor/ComponentEditors.hpp>
#include <phi/platform/Input.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/render/Renderer.hpp>
#include <phi/scene/Serialization.hpp>
#include <phi/ui/Ui.hpp>

#include <any>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace phi::editor {

enum class GizmoMode : u8 { Translate, Rotate };

/// The level editor, over a running game (UE5's editor viewport, in game):
/// while active, the game is paused and the mouse and keyboard edit the
/// active scene instead of playing it.
///
///   - left click selects what is under the cursor (Escape clears it)
///   - the gizmo's handles move it along world X, Y, Z (W) or turn it about
///     them (E); with snapping, by `translateSnap` meters or `rotateSnap`
///     radians
///   - the Details panel shows and edits its components
///   - right mouse held flies the camera: mouse to look, W A S D, Q / E
///     down and up, Shift faster, the wheel sets the speed; F frames the
///     selection
///   - Ctrl+Z undoes, Ctrl+Y (or Ctrl+Shift+Z) redoes, Ctrl+S saves (when
///     the application gave a save action)
///   - the Add panel places basic shapes and lights in front of the camera,
///     placeModel() a glTF file; Ctrl+D duplicates the selection, Delete
///     deletes it; the Details panel adds lights and a material override
///   - clicking a placed model selects the whole model, not one of its parts
///
/// Every edit (a drag, a slider pulled, a box ticked, an entity added or
/// deleted) is one undo step; adding and deleting entities need
/// `serializers`, which bring deleted entities back.
/// Shortcuts (W, E, F, Ctrl+Z...) go by the letter printed on the key, so
/// Ctrl+Z is Ctrl+Z on AZERTY; flying goes by position, so W A S D is
/// Z Q S D there, which the toolbar shows. The toolbar has buttons too.
class Editor {
public:
    /// What the editor looks through this frame.
    struct View {
        ecs::Entity camera;  ///< The camera the scene is drawn from.
        Extent2D extent{1, 1};
        /// Mesh bounds, for picking drawn objects (null: colliders, lights
        /// and cameras only).
        const render::IRenderer* renderer = nullptr;
    };

    explicit Editor(ComponentEditors components = ComponentEditors::withEngineComponents());

    /// Where the application's own components are added for the Details
    /// panel.
    [[nodiscard]] ComponentEditors& components() { return components_; }

    [[nodiscard]] bool active() const { return active_; }
    void setActive(bool active);

    /// One frame of editing: reads `input`, edits `world`, and draws the
    /// gizmo, the toolbar and the Details panel on `draw`'s overlay.
    /// `realDelta` (seconds, unscaled) paces the camera.
    void update(ecs::World& world, const platform::InputState& input, render::DebugDraw& draw, const View& view,
                f32 realDelta);

    [[nodiscard]] ecs::Entity selected() const { return selected_; }
    void select(ecs::World& world, ecs::Entity entity);

    [[nodiscard]] GizmoMode mode() const { return mode_; }
    void setMode(GizmoMode mode) { mode_ = mode; }
    bool snapping = true;
    f32 translateSnap = 0.25f;
    f32 rotateSnap = glm::radians(15.0f);
    f32 flySpeed = 6.0f;  ///< Meters per second.

    /// Saves the level (Ctrl+S and the toolbar's button); unset, the editor
    /// offers no saving.
    std::function<void()> onSave;
    /// How entities are written and read back: needed to add, duplicate
    /// and delete entities (undo brings deleted ones back from text).
    const scene::ComponentSerializers* serializers = nullptr;

    // --- Placing ---------------------------------------------------------------

    /// Creates an entity named `name` in front of the camera (on the ground
    /// when the view looks down at it), selects it, and records it for undo.
    /// `setup` gives it its components.
    ecs::Entity place(ecs::World& world, const View& view, std::string_view name,
                      const std::function<void(ecs::World&, ecs::Entity)>& setup);
    /// Places a glTF file (a render::ModelInstance) in front of the camera.
    ecs::Entity placeModel(ecs::World& world, const View& view, const std::string& path);
    /// Copies the selection (and what is attached below it) beside it, and
    /// selects the copy.
    ecs::Entity duplicateSelected(ecs::World& world);
    /// Deletes the selection and what is attached below it.
    bool deleteSelected(ecs::World& world);

    // --- Undo -------------------------------------------------------------------

    /// One component of one entity, as it was and as it became (empty:
    /// the entity did not have it). Or, with `hierarchy`, an entity and
    /// what is attached below it, created (`created`) or deleted.
    struct Change {
        Change() = default;
        Change(ecs::Entity entity_, TypeId type_, std::any before_, std::any after_)
            : entity(entity_), type(type_), before(std::move(before_)), after(std::move(after_)) {}
        /// An entity and what is attached below it, created or deleted.
        static Change hierarchyOf(ecs::Entity root, std::vector<ecs::Entity> members, ecs::Entity parent,
                                  bool created) {
            Change change;
            change.entity = root;
            change.members = std::move(members);
            change.parent = parent;
            change.created = created;
            return change;
        }

        ecs::Entity entity;
        TypeId type = 0;
        std::any before;
        std::any after;
        std::string hierarchy;  ///< The entities as scene-file text, to make them again.
        std::vector<ecs::Entity> members;  ///< Their handles, in the text's order.
        ecs::Entity parent;  ///< The root's parent, outside the text.
        bool created = false;
    };
    /// Records an edit made outside the editor, so Ctrl+Z reverts it.
    void record(Change change);
    bool undo(ecs::World& world);
    bool redo(ecs::World& world);
    [[nodiscard]] usize undoCount() const { return undo_.size(); }
    [[nodiscard]] usize redoCount() const { return redo_.size(); }
    /// Forgets the undo history and the selection (another level was opened).
    void clearHistory();
    /// Whether the level changed since it was last saved (or opened): an
    /// edit, an undo or a redo since markSaved(), or one under way.
    [[nodiscard]] bool modified() const { return revision_ != savedRevision_ || pending_.has_value(); }
    /// The level as it stands was saved.
    void markSaved() { savedRevision_ = revision_; }
    /// Points the history and the selection at `to[i]` wherever they refer
    /// to `from[i]`: the level was loaded again, as new entities.
    void remapEntities(std::span<const ecs::Entity> from, std::span<const ecs::Entity> to);
    /// A line shown under the toolbar ("Saved level.ini").
    void setStatus(std::string status) { status_ = std::move(status); }
    [[nodiscard]] const std::string& status() const { return status_; }

    // --- Picking ----------------------------------------------------------------

    /// The nearest entity under `pixel`: colliders exactly, drawn meshes by
    /// their bounds, lights and cameras by a small ball around them.
    [[nodiscard]] ecs::Entity pick(const ecs::World& world, const View& view, const Vec2& pixel) const;

    /// Whether the right mouse button is flying the camera (the window
    /// should capture the cursor).
    [[nodiscard]] bool navigating() const { return navigating_; }
    /// The toolbar's line naming the fly keys, as the keyboard prints them.
    [[nodiscard]] const std::string& flyHint() const { return flyHint_; }
    /// Whether the pointer is over the editor's panels or dragging a handle.
    [[nodiscard]] bool wantsPointer() const { return ui_.wantsPointer() || drag_.has_value(); }

    static constexpr f32 kHandlePixels = 9.0f;  ///< How near the cursor must be to a handle.
    static constexpr f32 kGizmoScale = 0.16f;   ///< Handle length per meter of distance from the camera.
    static constexpr usize kOutlinerPage = 14;
    static constexpr usize kMaxUndo = 256;

private:
    struct Drag {
        i32 axis = 0;  ///< 0, 1, 2: X, Y, Z.
        GizmoMode mode = GizmoMode::Translate;
        f32 start = 0.0f;  ///< Along the axis (meters) or around it (radians).
        f32 previousAngle = 0.0f;
        f32 turned = 0.0f;  ///< Accumulated, so dragging past half a turn keeps going.
        Mat4 startWorld{1.0f};
        std::any before;  ///< The Transform when the drag started.
    };
    struct Pending {
        ecs::Entity entity;
        TypeId type = 0;
        std::any before;
    };

    [[nodiscard]] render::CameraData cameraData(const ecs::World& world, const View& view) const;
    /// The handle under `pixel`: an axis, or -1.
    [[nodiscard]] i32 handleUnder(const ecs::World& world, const render::CameraData& camera, const View& view,
                                  const Vec2& pixel) const;
    void navigate(ecs::World& world, const platform::InputState& input, const View& view, f32 realDelta);
    void updateDrag(ecs::World& world, const platform::InputState& input, const render::CameraData& camera,
                    const View& view);
    void shortcuts(ecs::World& world, const platform::InputState& input, const View& view);
    void drawGizmo(const ecs::World& world, render::DebugDraw& draw, const render::CameraData& camera,
                   const View& view, i32 hovered) const;
    void drawPanels(ecs::World& world, render::DebugDraw& draw, const View& view);
    void drawOutliner(ecs::World& world, f32 top);
    void drawDetails(ecs::World& world, const View& view);
    void focus(ecs::World& world, const View& view);
    [[nodiscard]] render::BoundingSphere boundsOf(const ecs::World& world, const View& view, ecs::Entity entity) const;
    void commitPending(ecs::World& world);
    void apply(ecs::World& world, Change& change, bool forward);
    /// Makes a deleted hierarchy again from its text; the history's handles
    /// for it are updated to the new entities.
    void restore(ecs::World& world, Change& change);
    /// The selection's hierarchy (Transient parts left out) and its text.
    [[nodiscard]] std::vector<ecs::Entity> savedBranch(const ecs::World& world, ecs::Entity root) const;
    [[nodiscard]] Vec3 placement(const ecs::World& world, const View& view) const;
    void drawAddPanel(ecs::World& world, const View& view);
    [[nodiscard]] std::string changeTitle(const Change& change) const;

    ComponentEditors components_;
    ui::Context ui_;
    ui::Input currentInput_;  ///< This frame's, for the panels.
    bool active_ = false;
    bool navigating_ = false;
    GizmoMode mode_ = GizmoMode::Translate;
    ecs::Entity selected_;
    std::optional<Drag> drag_;
    std::optional<Pending> pending_;
    std::vector<Change> undo_;
    std::vector<Change> redo_;
    std::string status_;
    u64 revision_ = 0;       ///< Bumped by every edit, undo and redo.
    u64 savedRevision_ = 0;  ///< revision_ when the level was last saved.
    std::string flyHint_;
    usize outlinerPage_ = 0;
    bool addOpen_ = false;  ///< The Add panel is shown.
    usize outlinerRows_ = kOutlinerPage;  ///< As many as fit in the view.
};

/// The matrix placing `entity` in the world now, from its Transform and its
/// parent's last WorldTransform (identity without a Transform).
[[nodiscard]] Mat4 worldMatrixOf(const ecs::World& world, ecs::Entity entity);

/// After a Transform was set by hand: a rigid body starts again from rest
/// there, instead of flying off with its old speed or blending from where
/// it was.
void placedByHand(ecs::World& world, ecs::Entity entity);

}  // namespace phi::editor
