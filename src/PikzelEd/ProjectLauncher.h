#pragma once

#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "Pikzel/Renderer/Texture.h"
#include "PikzelEd/CustomTitleBar.h"
#include "PikzelEd/FileDialogs.h"
#include "PikzelImGui/ImGuiLayer.h"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace Pikzel {

class RecentProjects;
struct ImageData;
struct RecentProject;

// The small window PikzelEd shows when it is started without a project, for choosing one: from
// the recent projects, by creating a new one, or by browsing for an existing one. Recent
// projects can also be taken off the list, or deleted from disk.
//
// Recent projects are shown as cards, each with the project's thumbnail (see
// ProjectThumbnail.h), or a placeholder for a project without one. Thumbnails are read the first
// time their card is drawn, each into a texture of its own: there are at most
// RecentProjects::MaxCount of them, so the atlas the asset browser needs (see AssetThumbnails.h)
// would be more machinery than it saves.
//
// The launcher has a window, graphics device and ImGui layer of its own, and they are all
// destroyed before the editor creates its own. Sharing them with the editor would save
// creating a second device, a fraction of a second, but the editor would then need a state
// with no project open, and everything in it (the asset database, the renderer, the panels)
// would have to cope with that. Kept separate, the editor always has a project, from
// construction to destruction.
//
// The launcher only chooses: it checks that the folder chosen is a project, and leaves opening
// it, and adding it to the recent projects, to the editor.
class ProjectLauncher {
public:
   // error is shown until the user does something: why the project chosen last could not be opened,
   // or empty.
   ProjectLauncher(GraphicsApi api, RecentProjects& recentProjects, std::string error = {});
   ~ProjectLauncher();

   ProjectLauncher(const ProjectLauncher&) = delete;
   ProjectLauncher& operator=(const ProjectLauncher&) = delete;
   ProjectLauncher(ProjectLauncher&&) = delete;
   ProjectLauncher& operator=(ProjectLauncher&&) = delete;

   // Runs until the user chooses a project, and returns it, or closes the window, and returns
   // nothing.
   std::optional<std::filesystem::path> Run();

private:
   // A native dialog a button asked for (see RunDialogAction).
   enum class DialogAction {
      None,
      OpenProject,
      ChooseNewProjectLocation,
   };

   void DrawUi();
   void DrawHeader();
   void DrawRecentProjects(float width, float height);
   // Draws one project's card, which the Selectable before it covers, from min to max, outlined
   // while the mouse is over it.
   void DrawProjectCard(const RecentProject& project, ImVec2 min, ImVec2 max, bool exists, bool isHovered);
   void DrawActions();
   void DrawNewProjectPopup();
   void DrawDeletePopup();
   void RunDialogAction();

   // Chooses path, if it is a project. Otherwise shows why not.
   void Choose(const std::filesystem::path& path);
   void BeginNewProject();
   void DeleteProject(const std::filesystem::path& path);

   // A project's thumbnail, uploaded for ImGui to draw. Held by pointer, as ImGuiImage cannot
   // move.
   struct Thumbnail {
      Thumbnail(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, const ImageData& imageData);

      Texture texture;
      ImGuiImage image;
   };
   // The thumbnail of the project at path, read the first time it is asked for. Null for a
   // project without one, or whose thumbnail cannot be read.
   const Thumbnail* FindThumbnail(const std::filesystem::path& path);

   RecentProjects& m_RecentProjects;

   Window m_Window;
   // The header is the window's title bar, where the platform allows it. Before m_ImGui, whose
   // platform backend subclasses the window after it (see CustomTitleBar.h).
   CustomTitleBar m_TitleBar;
   GraphicsDevice m_Device;
   SwapChain m_SwapChain;
   ImGuiLayer m_ImGui;
   FileDialogs m_FileDialogs;
   // After m_ImGui, whose descriptor pool the images' sets come from, so destroyed before it.
   std::map<std::filesystem::path, std::unique_ptr<Thumbnail>> m_Thumbnails;

   std::optional<std::filesystem::path> m_ChosenProject;
   // The recent project selected in the list. Empty for none.
   std::filesystem::path m_SelectedProject;

   // What the new project popup is editing. Kept as UTF-8 text, as typed.
   std::string m_NewProjectName;
   std::string m_NewProjectLocation;

   // The project the delete popup asks about.
   std::filesystem::path m_ProjectToDelete;

   // The last thing that went wrong, shown at the bottom of the window until the next action.
   std::string m_Error;

   DialogAction m_DialogAction = DialogAction::None;
   // Popups are opened from where the main window's ID stack matches BeginPopupModal's, not
   // from inside the list's child window or context menus, so requests are recorded here.
   bool m_IsNewProjectPopupRequested = false;
   bool m_IsDeletePopupRequested = false;
};

}
