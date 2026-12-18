add_executable(nature
    src/Meshes.cpp
    src/Nature.cpp
    src/Sky.cpp
    src/Terrain.cpp
    src/Textures.cpp
    src/Vegetation.cpp)
target_link_libraries(nature PRIVATE phi::app)
phi_configure_target(nature)

phi_target_modules(nature
    window_glfw
    window_null
    rhi_vulkan
    rhi_null
    renderer_forward
    audio_null
    audio_openal)

# Application shaders, loaded from "app:/shaders/...".
phi_compile_shaders(nature_shaders
    OUTPUT_DIR ${PHI_ASSET_OUTPUT_DIR}/nature/shaders
    SOURCES
        shaders/sky.vert
        shaders/sky.frag)
add_dependencies(nature nature_shaders)

if(PHI_BUILD_TESTS)
    # The whole valley is built and simulated for a few frames, without a GPU.
    add_test(NAME nature.smoke
        COMMAND nature --headless --frames 10
                --set engine.modules=window_null,rhi_null,renderer_forward,audio_null
                --set nature.grass_density=0.3
                --set log.level=info
        WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
    set_tests_properties(nature.smoke PROPERTIES
        PASS_REGULAR_EXPRESSION "valley ready: [0-9]+ entities"
        FAIL_REGULAR_EXPRESSION "ERROR: AddressSanitizer|ERROR: LeakSanitizer|runtime error:")
endif()
