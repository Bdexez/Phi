phi_add_library(core
    SOURCES
        src/Assert.cpp
        src/Config.cpp
        src/Console.cpp
        src/DynamicLibrary.cpp
        src/Engine.cpp
        src/EventBus.cpp
        src/FileSystem.cpp
        src/FileWatcher.cpp
        src/GameplayTags.cpp
        src/JobSystem.cpp
        src/Json.cpp
        src/Log.cpp
        src/ModuleManager.cpp
        src/Reflection.cpp
        src/Scheduler.cpp
        src/TimerManager.cpp
        src/Trace.cpp
    PUBLIC_DEPS
        glm::glm
    PRIVATE_DEPS
        ${CMAKE_DL_LIBS})

# One projection / angle convention for the whole engine.
target_compile_definitions(phi_core PUBLIC
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_ENABLE_EXPERIMENTAL)

find_package(Threads REQUIRED)
target_link_libraries(phi_core PUBLIC Threads::Threads)
