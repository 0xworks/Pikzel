# PikzelEd, the Pikzel editor.
#
# The editor is a program built on the engine, like a game would be. The engine library does
# not depend on it, or on Dear ImGui. Editor sources live under src/PikzelEd and are included
# by their path from src, e.g. "PikzelEd/UI/Theme.h", like the engine's.

add_executable(PikzelEd)

target_sources(
   PikzelEd
   PRIVATE
      Main.cpp
      Editor.h
      Editor.cpp
      EditorCamera.h
      EditorCamera.cpp
      EntityEdits.h
      EntityEdits.cpp
      FileDialogs.h
      FileDialogs.cpp
      ProjectLauncher.h
      ProjectLauncher.cpp
      RecentProjects.h
      RecentProjects.cpp
      SelectionOutline.h
      SelectionOutline.cpp
      TransformGizmo.h
      TransformGizmo.cpp
      UndoHistory.h
      UndoHistory.cpp
      ViewportGrid.h
      ViewportGrid.cpp

      ImGui/ImGuiLayer.h
      ImGui/ImGuiLayer.cpp
      ImGui/ImGuiRenderer.h
      ImGui/ImGuiRenderer.cpp

      Panels/AssetBrowserPanel.h
      Panels/AssetBrowserPanel.cpp
      Panels/ConsolePanel.h
      Panels/ConsolePanel.cpp
      Panels/HierarchyPanel.h
      Panels/HierarchyPanel.cpp
      Panels/PropertiesPanel.h
      Panels/PropertiesPanel.cpp
      Panels/Panel.h
      Panels/Panel.cpp
      Panels/ViewportPanel.h
      Panels/ViewportPanel.cpp

      UI/LogicalPixels.h
      UI/Scoped.h
      UI/Theme.h
      UI/Theme.cpp
      UI/Widgets.h
      UI/Widgets.cpp
)

pikzel_add_shader(PikzelEd ImGui/ImGui.slang ENTRY_POINTS VertexMain FragmentMain)
pikzel_add_shader(PikzelEd SelectionOutline.slang ENTRY_POINTS VertexMain FragmentMain)
pikzel_add_shader(PikzelEd ViewportGrid.slang ENTRY_POINTS VertexMain FragmentMain)

# The fonts and their licences (see Resources/Fonts/README.md) go in a Fonts folder next to
# the executable, where Theme::LoadFonts looks for them.
add_custom_command(
   TARGET PikzelEd POST_BUILD
   COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Fonts" "$<TARGET_FILE_DIR:PikzelEd>/Fonts"
   VERBATIM
)

target_include_directories(PikzelEd PRIVATE "${PROJECT_SOURCE_DIR}/src")

# The engine keeps GLFW private. ImGui's GLFW platform backend, compiled into the imgui
# target, links it there; the editor only passes it the window's handle
# (Window::GetGlfwWindow()).
#
# ImGuizmo draws and drives the viewport's transform gizmo (see TransformGizmo.h).
# nativefiledialog-extended shows the operating system's file dialogs (see FileDialogs.h).
# nlohmann/json reads and writes the list of recent projects (see RecentProjects.h).
target_link_libraries(PikzelEd PRIVATE Pikzel::Pikzel imgui::imgui imguizmo::imguizmo nfd::nfd nlohmann_json::nlohmann_json)

pikzel_set_compile_options(PikzelEd)
set_target_properties(PikzelEd PROPERTIES FOLDER "Editor")
