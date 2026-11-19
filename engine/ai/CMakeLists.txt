phi_add_library(ai
    SOURCES
        src/BehaviorTree.cpp
        src/Navigation.cpp
    PUBLIC_DEPS
        phi::core
        phi::ecs
        phi::scene)
