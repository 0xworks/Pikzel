# PikzelImGui: the engine's Dear ImGui integration, shared by every program with a user
# interface built on the engine.
#
# It sits on the editor side of the runtime/editor boundary: it depends on the engine, and the
# engine never depends on it. Code inside an executable cannot be linked by another program, so
# what more than one tool needs lives here rather than in PikzelEd: the ImGui layer and its
# renderer backend, the theme and fonts, the standard property widgets, and the widgets for
# described fields. The editor links it, and so can examples and future tools (an asset viewer,
# an animation previewer) without linking the editor.
#
# Sources are included by their path from src, e.g. "PikzelImGui/Theme.h", like the engine's.

add_library(PikzelImGui STATIC)
add_library(Pikzel::PikzelImGui ALIAS PikzelImGui)

target_sources(
   PikzelImGui
   PRIVATE
      AssetDragDrop.h
      AssetDragDrop.cpp
      Branding.h
      Branding.cpp
      DuotoneIcons.h
      FieldWidgets.h
      FieldWidgets.cpp
      GraphEditor.h
      GraphEditor.cpp
      GraphHistory.h
      GraphHistory.cpp
      Icons.h
      ImGuiLayer.h
      ImGuiLayer.cpp
      ImGuiRenderer.h
      ImGuiRenderer.cpp
      JointPicker.h
      JointPicker.cpp
      LogicalPixels.h
      Scoped.h
      Theme.h
      Theme.cpp
      Widgets.h
      Widgets.cpp
)

# Compiled into the shared runtime output directory's Shaders folder, next to every executable,
# like the engine's own shaders.
pikzel_add_shader(PikzelImGui ImGui.slang ENTRY_POINTS VertexMain FragmentMain)

# The fonts and their licences (see Resources/Fonts/README.md) go in a Fonts folder in the
# shared runtime output directory, next to every executable, where Theme::LoadFonts looks for
# them.
add_custom_command(
   TARGET PikzelImGui POST_BUILD
   COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Fonts" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Fonts"
   VERBATIM
)

target_include_directories(PikzelImGui PUBLIC "${PROJECT_SOURCE_DIR}/src")

# The engine and ImGui are PUBLIC: the headers here use engine types (Frame, Texture) and
# ImGui's (ImVec4, ImTextureID). imgui-node-editor is PRIVATE: only GraphEditor.cpp uses it, and
# no header here exposes its types, so programs using the graph editor never see it. So is the asset
# pipeline: the asset pickers list what is in its database.
#
# The engine keeps GLFW private. ImGui's GLFW platform backend, compiled into the imgui target,
# links it there; the layer only passes it the window's handle (Window::GetGlfwWindow()).
target_link_libraries(PikzelImGui PUBLIC Pikzel::Pikzel imgui::imgui PRIVATE Pikzel::PikzelAssetPipeline imgui_node_editor::imgui_node_editor)

pikzel_set_compile_options(PikzelImGui)
pikzel_use_precompiled_headers(PikzelImGui <imgui.h>)
set_target_properties(PikzelImGui PROPERTIES FOLDER "Editor")
