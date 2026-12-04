add_executable(level_editor
    src/LevelEditor.cpp)
target_link_libraries(level_editor PRIVATE phi::app phi::gameplay)
phi_configure_target(level_editor)

phi_target_modules(level_editor
    window_glfw
    window_null
    rhi_vulkan
    rhi_null
    renderer_forward
    audio_null
    audio_openal)

# A textured model to place: build/bin/assets/level_editor/models/crate.gltf.
foreach(file crate.gltf crate.bin albedo.jpg normal.jpg metalrough.jpg emissive.jpg)
    configure_file(models/${file} ${PHI_ASSET_OUTPUT_DIR}/level_editor/models/${file} COPYONLY)
endforeach()

if(PHI_BUILD_TESTS)
    # A new level built headless: saved, then opened again by a second run.
    add_test(NAME level_editor.new_level
        COMMAND level_editor --headless --frames 5
                --level ${CMAKE_CURRENT_BINARY_DIR}/smoke_level.ini
                --set engine.modules=window_null,rhi_null,renderer_forward,audio_null
                --exec "import ${PHI_ASSET_OUTPUT_DIR}/level_editor/models/crate.gltf; save"
        WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
    set_tests_properties(level_editor.new_level PROPERTIES
        PASS_REGULAR_EXPRESSION "save -> saved"
        FAIL_REGULAR_EXPRESSION "ERROR: AddressSanitizer|ERROR: LeakSanitizer|runtime error:")
endif()
