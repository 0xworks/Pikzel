# PikzelEd, the Pikzel editor.
#
# The editor is a program built on the engine, like a game would be. The engine library does
# not depend on it, or on Dear ImGui. Editor sources live under src/PikzelEd and are included
# by their path from src, e.g. "PikzelImGui/Theme.h", like the engine's.

# PikzelEdCore: the editing code that needs no window, GPU or ImGui, and is thus amenable to unit testing.
# This library is linked by the editor and by the unit tests. It, in turn, links only the engine and the asset
# pipeline, which keeps ImGui out of it.
add_library(PikzelEdCore STATIC)
add_library(Pikzel::PikzelEdCore ALIAS PikzelEdCore)

target_sources(
   PikzelEdCore
   PRIVATE
      AssetCompileQueue.h
      AssetCompileQueue.cpp
      Autosave.h
      Autosave.cpp
      DocumentFile.h
      DocumentFile.cpp
      EditorCamera.h
      EditorCamera.cpp
      EditorContext.h
      EditorContext.cpp
      EntityClipboard.h
      EntityCommands.h
      EntityCommands.cpp
      EntityEdits.h
      EntityEdits.cpp
      EntityFraming.h
      EntityFraming.cpp
      EntityIcons.h
      EntityIcons.cpp
      EntityPicking.h
      EntityPicking.cpp
      EntitySelection.h
      EntitySelection.cpp
      GroupTransform.h
      GroupTransform.cpp
      HierarchySearch.h
      HierarchySearch.cpp
      MultiEdit.h
      MultiEdit.cpp
      PrefabEdits.h
      PrefabEdits.cpp
      SnapshotHistory.h
      UndoHistory.h
      UndoHistory.cpp
)

target_include_directories(PikzelEdCore PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(PikzelEdCore PUBLIC Pikzel::Pikzel Pikzel::PikzelAssetPipeline)
pikzel_set_compile_options(PikzelEdCore)
set_target_properties(PikzelEdCore PROPERTIES FOLDER "Editor")

add_executable(PikzelEd)

target_sources(
   PikzelEd
   PRIVATE
      Main.cpp
      AssetPreviewScene.h
      AssetPreviewScene.cpp
      AssetThumbnails.h
      AssetThumbnails.cpp
      CodeEditor.h
      CodeEditor.cpp
      Editor.h
      Editor.cpp
      EditorDocument.h
      EditorDocument.cpp
      EditorSettingsFile.h
      EditorSettingsFile.cpp
      EntityCommandControls.h
      EntityCommandControls.cpp
      FileChangeControls.h
      FileChangeControls.cpp
      FileDialogs.h
      FileDialogs.cpp
      GamePackaging.h
      GamePackaging.cpp
      PhysicsDebugLines.h
      PhysicsDebugLines.cpp
      ProjectLauncher.h
      ProjectLauncher.cpp
      ProjectThumbnail.h
      ProjectThumbnail.cpp
      RagdollMeshes.h
      RagdollMeshes.cpp
      HistoryControls.h
      HistoryControls.cpp
      PackageJob.h
      PackageJob.cpp
      RecentProjects.h
      RecentProjects.cpp
      ScenePreview.h
      ScenePreview.cpp
      ScriptProject.h
      ScriptProject.cpp
      SelectionOutline.h
      SelectionOutline.cpp
      SunLight.h
      SunLight.cpp
      Toasts.h
      Toasts.cpp
      TransformGizmo.h
      TransformGizmo.cpp
      Trash.h
      Trash.cpp
      ViewportDebugLines.h
      ViewportDebugLines.cpp
      ViewportGrid.h
      ViewportGrid.cpp

      Panels/AssetBrowserPanel.h
      Panels/AssetBrowserPanel.cpp
      Panels/AssetEditorPanel.h
      Panels/AssetEditorPanel.cpp
      Panels/AssetFileEditorPanel.h
      Panels/AssetFileEditorPanel.cpp
      Panels/AssetViewerPanel.h
      Panels/AssetViewerPanel.cpp
      Panels/BoneMaskEditorPanel.h
      Panels/BoneMaskEditorPanel.cpp
      Panels/ClipViewerPanel.h
      Panels/ClipViewerPanel.cpp
      Panels/CollisionLayersPanel.h
      Panels/CollisionLayersPanel.cpp
      Panels/ConsolePanel.h
      Panels/ConsolePanel.cpp
      Panels/GraphPanel.h
      Panels/GraphPanel.cpp
      Panels/HierarchyPanel.h
      Panels/HierarchyPanel.cpp
      Panels/InputPanel.h
      Panels/InputPanel.cpp
      Panels/MixerPanel.h
      Panels/MixerPanel.cpp
      Panels/MaterialEditorPanel.h
      Panels/MaterialEditorPanel.cpp
      Panels/PrefabEditorPanel.h
      Panels/PrefabEditorPanel.cpp
      Panels/PropertiesPanel.h
      Panels/PropertiesPanel.cpp
      Panels/RagdollEditorPanel.h
      Panels/RagdollEditorPanel.cpp
      Panels/ScriptsPanel.h
      Panels/ScriptsPanel.cpp
      Panels/Panel.h
      Panels/Panel.cpp
      Panels/ViewportPanel.h
      Panels/ViewportPanel.cpp
)

# The icon for the executable and its windows (see Resources/PikzelEd.rc). Other platforms have
# no icon embedded in the executable.
if(WIN32)
   target_sources(PikzelEd PRIVATE Resources/PikzelEd.rc)
endif()

# The title bar the editor and the project launcher draw in place of the native one has a backend
# per platform (see CustomTitleBar.h). The Windows one sets the frame with the desktop window
# manager (dwmapi).
target_sources(PikzelEd PRIVATE CustomTitleBar.h CustomTitleBar.cpp)
if(WIN32)
   target_sources(PikzelEd PRIVATE CustomTitleBarWin32.cpp)
   target_link_libraries(PikzelEd PRIVATE dwmapi)
   # SHFileOperation, which moves deleted assets to the Recycle Bin (see Trash.h).
   target_link_libraries(PikzelEd PRIVATE shell32)
else()
   target_sources(PikzelEd PRIVATE CustomTitleBarNative.cpp)
endif()

pikzel_add_shader(PikzelEd AssetThumbnails.slang ENTRY_POINTS VertexMain FragmentMain)
pikzel_add_shader(PikzelEd SelectionOutline.slang ENTRY_POINTS VertexMain FragmentMain)
pikzel_add_shader(PikzelEd ViewportGrid.slang ENTRY_POINTS VertexMain FragmentMain INCLUDE_DIRECTORIES "${PROJECT_SOURCE_DIR}/src/Pikzel/Renderer/Shaders")

target_include_directories(PikzelEd PRIVATE "${PROJECT_SOURCE_DIR}/src")

# PikzelImGui is the ImGui integration, theme and widgets the editor shares with other tools
# (see src/PikzelImGui/CMakeLists.txt); it brings the engine and ImGui with it.
#
# ImGuizmo draws and drives the viewport's transform gizmo (see TransformGizmo.h).
# nativefiledialog-extended shows the operating system's file dialogs (see FileDialogs.h).
# nlohmann/json reads and writes the list of recent projects (see RecentProjects.h).
target_link_libraries(PikzelEd PRIVATE Pikzel::PikzelEdCore Pikzel::PikzelImGui Pikzel::PikzelAssetPipeline imguizmo::imguizmo nfd::nfd nlohmann_json::nlohmann_json)

# Runs C# scripts, so needs the engine's managed assembly built.
add_dependencies(PikzelEd PikzelManaged)
# File > Package Game copies the player built beside the editor.
if(PKZL_BUILD_PLAYER)
   add_dependencies(PikzelEd PikzelPlayer)
endif()

pikzel_set_compile_options(PikzelEd)
pikzel_use_precompiled_headers(PikzelEd <imgui.h>)
set_target_properties(PikzelEd PROPERTIES FOLDER "Editor")
