add_executable(sanctuary
    src/Meshes.cpp
    src/Sanctuary.cpp
    src/Sky.cpp
    src/Terrain.cpp
    src/Textures.cpp)
target_link_libraries(sanctuary PRIVATE phi::app)
phi_configure_target(sanctuary)

phi_target_modules(sanctuary
    window_glfw
    window_null
    rhi_vulkan
    rhi_null
    renderer_forward
    audio_null
    audio_openal)

# Application shaders, loaded from "app:/shaders/...".
phi_compile_shaders(sanctuary_shaders
    OUTPUT_DIR ${PHI_ASSET_OUTPUT_DIR}/sanctuary/shaders
    SOURCES
        shaders/sky.vert
        shaders/sky.frag
        shaders/cube.frag
        shaders/convolve.frag
        shaders/terrain.vert
        shaders/terrain.frag
        shaders/water.vert
        shaders/water.frag
        shaders/water_fallback.frag
        shaders/snapshot.frag
        shaders/sunbeam.vert
        shaders/sunbeam.frag)
add_dependencies(sanctuary sanctuary_shaders)

if(PHI_BUILD_TESTS)
    # Smoke test: builds the sanctuary clearing and simulates a few frames headless.
    add_test(NAME sanctuary.smoke
        COMMAND sanctuary --headless --frames 8
                --set engine.modules=window_null,rhi_null,renderer_forward,audio_null
                --set sanctuary.foliage_density=0.35
                --set log.level=info
        WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
    set_tests_properties(sanctuary.smoke PROPERTIES
        PASS_REGULAR_EXPRESSION "sanctuary ready: [0-9]+ entities"
        FAIL_REGULAR_EXPRESSION "ERROR: AddressSanitizer|ERROR: LeakSanitizer|runtime error:")
endif()
