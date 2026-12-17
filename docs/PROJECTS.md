# Studio projects

Build the sandbox as described in [Studio](STUDIO.md). Pass a project directory to start Studio. New projects include a navigation camera, a game camera, a global volume and a sun. The two cameras can have the same display name. Their roles distinguish them.

## Import, edit and move a project

Run these commands from the repository root in one shell. Each command starts a new process. The null modules exercise persistence without a display.

```sh
BIN="$PWD/build-release/bin/sandbox"
WORK="$(mktemp -d)"
P="$WORK/Lamps"
edit_project() {
  "$BIN" --modules window_null,rhi_null,renderer_forward,audio_null \
    --frames 6 --set jobs.threads=2 --set engine.forced_delta=0.0167 \
    --set "studio.project=$P" "$@"
}
edit_project --set studio.new=true
edit_project --set studio.import=lamp --set studio.place=true --set "studio.position=-1.1 0 0"
edit_project --set studio.select=Lamp --set studio.duplicate=true --set studio.rename=Twin \
  --set "studio.position=0.5 0 0" --set studio.roughness=0.82 \
  --set "studio.color=0.7 0.18 0.04 1" --set studio.move=Props/lantern.gltf
mv "$P" "$WORK/Moved"
P="$WORK/Moved"
edit_project --set studio.play=true
"$BIN" --set jobs.threads=2 --set "studio.project=$P" --set studio.browser=true \
  --set sandbox.hierarchy=true --set window.width=1600 --set window.height=900
```

Look for two animated models in the log. The first pole retains roughness 0.45. The second pole has the local color and roughness 0.82. Copy the entire project folder to keep its catalogue, models and scenes together.

## Edit in the viewport

- Press M to toggle the project browser. Click **Enter path or name**, type an ASCII path to a self-contained glTF or GLB file and press Enter. Leave the field empty to import the bundled lamp. Use **Next asset** and **Place in front of camera**. Undo placement with U. To move a model, enter a relative destination such as `Props/fixture.gltf` and click **Move within Assets**.
- Press H for the hierarchy. Select an imported root and press F10 to duplicate its branch. Type a name in the browser and click **Rename selection**. Select a mesh such as Pole to edit its material. Adjust the sliders and click **Apply to this mesh**. The project saves local changes relative to the shared material. The properties panel also edits supported light, camera, collider and volume fields.
- Click a surface or instance, then drag an axis. T cycles translation, rotation and scaling. L toggles local and world axes. X toggles snapping in steps of 0.25 m, 15 degrees or 0.1 scale. Escape cancels a drag. F frames the pivot. Shift-click adds objects for translation. The active object previews the displacement and the others follow on release. Selected descendants move with their parent only once.
- U and I undo and redo document edits. Imports and catalogue moves persist separately. F5 saves the scene. F9 discards pending scene changes and reloads the saved file. P starts or stops an isolated simulation with the game camera. K pauses and N advances a fixed tick.

## Manage files at launch

Use these options with `--set studio.project=...`. Use a fresh directory for `studio.new=true`. Inspect the scenes in the `[scenes]` section of `project.ini`. Paths are relative to the project root.

| Option | Effect |
| --- | --- |
| `studio.scene=Main` | Open this scene instead of the startup scene. |
| `studio.save_as=Gallery` | Save a separate scene and make it the startup scene. |
| `studio.migrate=/path/to/studio_scene.ini` | With `studio.new=true`, copy a legacy reference shot using the known Studio resources. The original file stays in place. |
| `studio.asset=Lamp` | Choose the catalogue ID for import, placement, move or reimport. The launch default is Lamp. |
| `studio.import=/path/to/file.glb` | Import a self-contained model. Keep external buffers and images embedded. |
| `studio.reimport=/path/to/revision.glb` | Load a compatible revision on opening. This changes shared data. Existing local overrides take precedence. Malformed files and incompatible node or material mappings are rejected. Skinned replacements are unsupported. |
| `studio.select=Twin` | Choose a unique display name for scripted edits. A material edit on a branch uses its first mesh. |
| `studio.albedo=Lamp/texture/0` | Override the selected mesh's base color texture if the catalogue contains that reference. |

Use `ctest --preset release -j 1 --no-tests=error --output-on-failure -R 'sandbox[.]project|StudioProject|StudioPick|StudioHierarchy|SceneDocument'` for the process and document checks. To measure hierarchy rows independently, run `build-release/bin/phi_tests --gtest_also_run_disabled_tests --gtest_filter=StudioHierarchy.DISABLED_ProfileVisibleRows`.
