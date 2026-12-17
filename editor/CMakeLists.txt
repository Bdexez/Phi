# Tools are a leaf dependency. No runtime target links against the editor.
add_library(phi_editor STATIC Browser.cpp Gizmo.cpp Picking.cpp Project.cpp Roles.cpp Hierarchy.cpp Outliner.cpp SceneDocument.cpp)
add_library(phi::editor ALIAS phi_editor)
target_include_directories(phi_editor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(phi_editor PUBLIC phi::app phi::ui)
phi_configure_target(phi_editor)
