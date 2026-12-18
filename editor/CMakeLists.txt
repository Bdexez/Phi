# Tools are a leaf dependency. No runtime target links against the studio tools.
add_library(phi_studio_tools STATIC Browser.cpp Gizmo.cpp Picking.cpp Project.cpp Roles.cpp Hierarchy.cpp Outliner.cpp SceneDocument.cpp)
add_library(phi::studio_tools ALIAS phi_studio_tools)
target_include_directories(phi_studio_tools PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(phi_studio_tools PUBLIC phi::app phi::ui)
phi_configure_target(phi_studio_tools)
