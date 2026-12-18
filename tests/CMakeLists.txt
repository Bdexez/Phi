find_package(GTest QUIET)
if(NOT GTest_FOUND)
    message(WARNING "phi: GoogleTest not found, tests are disabled")
    return()
endif()
include(GoogleTest)

# A minimal module used to exercise the module system end to end (as a real
# plugin in shared builds, statically registered otherwise).
phi_add_module(test_plugin
    SOURCES plugins/TestPlugin.cpp
    DEPS phi::core phi::scene)
target_include_directories(phi_module_test_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

add_executable(phi_tests
    ai/AiTests.cpp
    ai/EqsTests.cpp
    ai/PerceptionTests.cpp
    animation/AnimationTests.cpp
    animation/IkTests.cpp
    animation/SequencerTests.cpp
    app/ApplicationTests.cpp
    core/ConfigTests.cpp
    core/ConsoleTests.cpp
    core/JsonTests.cpp
    core/EngineTests.cpp
    core/EventBusTests.cpp
    core/FileSystemTests.cpp
    core/FileWatcherTests.cpp
    core/GameplayTagTests.cpp
    core/HandleTests.cpp
    core/JobSystemTests.cpp
    core/LogTests.cpp
    core/ModuleManagerTests.cpp
    core/ReflectionTests.cpp
    core/SchedulerTests.cpp
    core/ServiceRegistryTests.cpp
    core/TimerManagerTests.cpp
    core/TraceTests.cpp
    core/TypeIdTests.cpp
    ecs/WorldTests.cpp
    particles/ParticleTests.cpp
    physics/PhysicsTests.cpp
    platform/InputTests.cpp
    assets/AssetTests.cpp
    assets/JpegTests.cpp
    assets/AudioTests.cpp
    assets/GltfTests.cpp
    assets/HeightfieldTests.cpp
    assets/PngTests.cpp
    assets/ZlibTests.cpp
    audio/AudioComponentsTests.cpp
    audio/MixerTests.cpp
    render/CameraShakeTests.cpp
    render/PostProcessTests.cpp
    render/RenderGraphTests.cpp
    rhi/RhiTests.cpp
    scene/AbilitySystemTests.cpp
    scene/BvhTests.cpp
    scene/SaveGameTests.cpp
    scene/SceneDocumentTests.cpp
    scene/SceneTests.cpp
    scene/SplineTests.cpp
    scene/StreamingTests.cpp
    editor/ComponentEditorsTests.cpp
    editor/EditorTests.cpp
    editor/GizmoTests.cpp
    gameplay/GameplayTests.cpp
    ui/ConsoleOverlayTests.cpp
    ui/StatsOverlayTests.cpp
    ui/UiTests.cpp
    ui/HierarchyTests.cpp
    ui/PickingTests.cpp
    ui/LensEditorTests.cpp
    robustness/MutationTests.cpp
    ../samples/sandbox/src/SettingsPanel.cpp
    ../samples/sandbox/src/FlyCamera.cpp
    ../samples/sandbox/src/Studio.cpp
    integration/HeadlessEngineTests.cpp)
target_include_directories(phi_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(phi_tests PRIVATE
    phi::studio_tools
    phi::gameplay
    phi::core
    phi::ecs
    phi::platform
    phi::rhi
    phi::assets
    phi::audio
    phi::animation
    phi::particles
    phi::ui
    phi::scene
    phi::render
    phi::app
    phi::physics
    phi::ai
    phi::editor
    GTest::gtest
    GTest::gtest_main)
phi_configure_target(phi_tests)
phi_target_modules(phi_tests test_plugin window_null rhi_null rhi_vulkan renderer_forward audio_null audio_openal)

phi_compile_shaders(phi_test_shaders
    OUTPUT_DIR ${PHI_ASSET_OUTPUT_DIR}/tests/shaders
    SOURCES
        shaders/test_compute.comp)
add_dependencies(phi_tests phi_test_shaders)

# A test that deadlocks (the job system's, say) fails after two minutes
# rather than ctest's default 25: the slowest takes about 6 s under TSan.
gtest_discover_tests(phi_tests
    WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    DISCOVERY_TIMEOUT 30
    PROPERTIES TIMEOUT 120)
