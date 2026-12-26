#include "PikzelEd/ProjectLauncher.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Renderer/GpuAssets.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/ScriptProject.h"
#include "PikzelEd/ProjectThumbnail.h"
#include "PikzelEd/RecentProjects.h"
#include "PikzelImGui/Branding.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
// RenderTextEllipsis, for shortening long paths to fit, is part of ImGui's internal API.
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

constexpr float s_ActionsWidth = 170.0f;


// "3 days ago" for recent times, and the date for older ones.
std::string
FormatLastOpened(const std::chrono::system_clock::time_point time) {
   using namespace std::chrono;
   const auto age = system_clock::now() - time;
   const auto ago = [](const int64_t count, const std::string_view unit) {
      return std::format("{} {}{} ago", count, unit, count == 1 ? "" : "s");
   };
   if (age < minutes(1)) {
      return "Just now";
   }
   if (age < hours(1)) {
      return ago(duration_cast<minutes>(age).count(), "minute");
   }
   if (age < days(1)) {
      return ago(duration_cast<hours>(age).count(), "hour");
   }
   if (age < days(30)) {
      return ago(duration_cast<days>(age).count(), "day");
   }
   return std::format("{:%d %b %Y}", floor<days>(time));
}


// Why name cannot be a project folder's name, or empty if it can. The characters refused are
// those Windows does not allow in file names, refused everywhere so that projects can move
// between platforms.
std::string_view
CheckProjectName(const std::string_view name) {
   if (name.empty()) {
      return "Give the project a name.";
   }
   if (name.find_first_of("<>:\"/\\|?*") != std::string_view::npos) {
      return "A name cannot contain any of < > : \" / \\ | ? *";
   }
   if (name == "." || name == ".." || name.front() == ' ' || name.back() == ' ' || name.back() == '.') {
      return "A name cannot start or end with a space, or end with a dot.";
   }
   return {};
}


// Where a new project goes unless the user says otherwise: beside the most recent one, which
// is where people tend to keep their projects.
std::filesystem::path
GetDefaultProjectLocation(const RecentProjects& recentProjects) {
   if (!recentProjects.Get().empty()) {
      return recentProjects.Get().front().path.parent_path();
   }
   return std::filesystem::current_path();
}


void
ClearImGuiInput() {
   // See Editor::RunFileAction: ImGui misses what is released over a native dialog.
   ImGuiIO& io = ImGui::GetIO();
   io.ClearInputKeys();
   io.ClearInputMouse();
}


void
CenterNextPopup() {
   ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
}

}


ProjectLauncher::ProjectLauncher(const GraphicsApi api, RecentProjects& recentProjects, std::string error)
: m_RecentProjects(recentProjects)
, m_Window({.title = "PikzelEd", .width = 920, .height = 620, .isResizable = false})
, m_TitleBar(m_Window)
, m_Device({.api = api})
, m_SwapChain(m_Device, m_Window)
, m_ImGui(m_Window, m_Device, m_SwapChain, {})
, m_FileDialogs(m_Window)
, m_Error(std::move(error)) {
   if (!m_RecentProjects.Get().empty()) {
      m_SelectedProject = m_RecentProjects.Get().front().path;
   }
}


ProjectLauncher::~ProjectLauncher() {
   m_Device.WaitIdle();
}


ProjectLauncher::Thumbnail::Thumbnail(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, const ImageData& imageData)
: texture(UploadTexture(device, imageData))
, image(imGuiRenderer, texture) {
}


// A thumbnail that cannot be read is logged once, and the project shown with the placeholder:
// the picture is a convenience, and should never stop a project being opened.
const ProjectLauncher::Thumbnail*
ProjectLauncher::FindThumbnail(const std::filesystem::path& path) {
   if (const auto found = m_Thumbnails.find(path); found != m_Thumbnails.end()) {
      return found->second.get();
   }
   std::unique_ptr<Thumbnail>& thumbnail = m_Thumbnails[path];
   try {
      if (const std::optional<ImageData> image = LoadProjectThumbnail(path)) {
         thumbnail = std::make_unique<Thumbnail>(m_Device, m_ImGui.GetRenderer(), *image);
      }
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("Cannot show the thumbnail of '{}': {}", Filesystem::ToUtf8(path), e.what());
   }
   return thumbnail.get();
}


std::optional<std::filesystem::path>
ProjectLauncher::Run() {
   while (!m_Window.ShouldClose() && !m_ChosenProject) {
      PKZL_PROFILE_FRAME();
      Window::PollEvents();
      if (m_Window.IsMinimized()) {
         Window::WaitEvents();
         continue;
      }

      m_ImGui.BeginFrame();
      DrawUi();
      RunDialogAction();

      auto frame = m_SwapChain.BeginFrame();
      if (!frame) {
         m_ImGui.EndFrame();
         continue;
      }
      m_ImGui.Render(*frame);
      m_SwapChain.EndFrame();
   }
   return m_ChosenProject;
}


// One window filling the main viewport: the wordmark across the top, then a heading, the recent
// projects on the left, the actions down the right, and the last error along the bottom.
void
ProjectLauncher::DrawUi() {
   const ImGuiViewport* viewport = ImGui::GetMainViewport();
   ImGui::SetNextWindowPos(viewport->WorkPos);
   ImGui::SetNextWindowSize(viewport->WorkSize);
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(16_lp, 14_lp));
   const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
   if (ImGui::Begin("Launcher", nullptr, flags)) {
      DrawHeader();
      {
         const ScopedFont font(nullptr, Theme::HeadingFontSize);
         ImGui::TextUnformatted("Projects");
      }
      ImGui::Spacing();

      const ImGuiStyle& style = ImGui::GetStyle();
      const ImVec2 available = ImGui::GetContentRegionAvail();
      // A line is kept at the bottom for errors, so the list does not jump when one appears,
      // unless it is a long one that needs more.
      const float errorHeight = std::max(ImGui::GetTextLineHeight(), ImGui::CalcTextSize(m_Error.c_str(), nullptr, false, available.x).y);
      const float listHeight = available.y - errorHeight - 2.0f * style.ItemSpacing.y;
      DrawRecentProjects(available.x - s_ActionsWidth * GetUiScale() - style.ItemSpacing.x, listHeight);
      ImGui::SameLine();
      DrawActions();

      if (!m_Error.empty()) {
         const ScopedColor color(ImGuiCol_Text, Theme::Error);
         ImGui::TextWrapped("%s", m_Error.c_str());
      }

      // Opened here, in the main window's ID scope, where their BeginPopupModal calls are.
      if (std::exchange(m_IsNewProjectPopupRequested, false)) {
         ImGui::OpenPopup("New Project");
      }
      if (std::exchange(m_IsDeletePopupRequested, false)) {
         ImGui::OpenPopup("Delete Project");
      }
      DrawNewProjectPopup();
      DrawDeletePopup();
   }
   ImGui::End();
}


// A band across the top of the window, darker than the rest, holding the wordmark. Where the
// platform allows it, the band is the window's title bar too (see CustomTitleBar.h): dragging it
// moves the window, and the window's buttons are at its top right. The launcher cannot be resized,
// so they are minimize and close only.
void
ProjectLauncher::DrawHeader() {
   const float wordmarkHeight = 40_lp;
   const float bandPadding = 16_lp;
   const float bandHeight = wordmarkHeight + 2.0f * bandPadding;

   const ImVec2 windowPos = ImGui::GetWindowPos();
   const ImVec2 bandMax(windowPos.x + ImGui::GetWindowWidth(), windowPos.y + bandHeight);
   const ImVec2 cursor = ImGui::GetCursorScreenPos();
   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   drawList.AddRectFilled(windowPos, bandMax, ImGui::GetColorU32(Theme::Background0));
   Branding::DrawWordmark(drawList, ImVec2(cursor.x, windowPos.y + bandPadding), wordmarkHeight, ImGui::GetColorU32(Theme::Text));

   // The wordmark takes no clicks, so all of the band but the buttons is the caption. As in the
   // editor, a click must reach ImGui while a popup is open, to close it, and the mouse must stay
   // with ImGui while an item is being dragged.
   TitleBarLayout titleBar = {
      .caption = {windowPos.x, windowPos.y, bandMax.x, bandMax.y},
      .isCaptionEnabled = !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) && !ImGui::IsAnyItemActive(),
   };
   if (m_TitleBar.IsEnabled()) {
      // As tall as the editor's bar, and so as a native caption. ImGui clips a window's contents
      // inside its padding, and the buttons go right up to the window's edge.
      ImGui::PushClipRect(windowPos, bandMax, false);
      m_TitleBar.DrawWindowButtons(titleBar, bandMax.x, windowPos.y, 32_lp);
      ImGui::PopClipRect();
   }
   m_TitleBar.SetLayout(std::move(titleBar));

   // Takes up the band, less the window padding the cursor started below, so that what comes
   // next is the window padding below the band.
   ImGui::SetCursorScreenPos(cursor);
   ImGui::Dummy(ImVec2(0.0f, bandHeight - ImGui::GetStyle().ItemSpacing.y));
}


// Each project is a card: its thumbnail, with its folder's name and when it was last opened
// beneath, and its full path in a tooltip. The cards fill rows as wide as the list, as many to a
// row as fit at their smallest width, stretched to share the rest. A project that is no longer
// there is shown greyed out, and can only be taken off the list.
void
ProjectLauncher::DrawRecentProjects(const float width, const float height) {
   const ScopedColor background(ImGuiCol_ChildBg, Theme::Background0);
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(10_lp, 10_lp));
   const ScopedStyle spacing(ImGuiStyleVar_ItemSpacing, ImVec2(10_lp, 10_lp));
   if (!ImGui::BeginChild("RecentProjects", ImVec2(width, height), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding)) {
      ImGui::EndChild();
      return;
   }

   if (m_RecentProjects.Get().empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("No recent projects. Create a new project, or open an existing one.");
   }

   // Room is left for the scroll bar whether or not it is showing, so that the cards do not
   // change size as the list grows past the window.
   const float available = ImGui::GetContentRegionAvail().x - (ImGui::GetScrollMaxY() > 0.0f ? 0.0f : ImGui::GetStyle().ScrollbarSize);
   const float gap = ImGui::GetStyle().ItemSpacing.x;
   const int columns = std::max(1, static_cast<int>((available + gap) / (180_lp + gap)));
   const float cardWidth = std::floor((available - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));
   const float cardPadding = 4_lp;
   const float imageHeight = std::round((cardWidth - 2.0f * cardPadding) * static_cast<float>(ProjectThumbnailHeight) / static_cast<float>(ProjectThumbnailWidth));
   const float cardHeight = imageHeight + 2.0f * ImGui::GetTextLineHeight() + 4.0f * cardPadding;

   // Copied, because removing a project from inside the loop would change the list under it.
   const std::vector<RecentProject> projects = m_RecentProjects.Get();
   for (std::size_t i = 0; i < projects.size(); ++i) {
      const RecentProject& project = projects[i];
      const ScopedId id(static_cast<int>(i));
      const bool exists = AssetDatabase::IsProjectDirectory(project.path);
      if (i % static_cast<std::size_t>(columns) != 0) {
         ImGui::SameLine();
      }

      // Hovering and pressing leave the card's background as it is, selected or not: the card
      // under the mouse is outlined instead (see DrawProjectCard).
      const bool isSelected = m_SelectedProject == project.path;
      const ImVec4 cardBackground = isSelected ? ImGui::GetStyleColorVec4(ImGuiCol_Header) : ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
      bool isClicked = false;
      {
         const ScopedColor hovered(ImGuiCol_HeaderHovered, cardBackground);
         const ScopedColor active(ImGuiCol_HeaderActive, cardBackground);
         isClicked = ImGui::Selectable("##Project", isSelected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(cardWidth, cardHeight));
      }
      if (isClicked) {
         m_SelectedProject = project.path;
         m_Error.clear();
         if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            Choose(project.path);
         }
      }
      const bool isHovered = ImGui::IsItemHovered();
      ImGui::SetItemTooltip("%s", Filesystem::ToUtf8(project.path).c_str());
      if (ImGui::BeginPopupContextItem()) {
         m_SelectedProject = project.path;
         if (ImGui::MenuItem(PKZL_ICON_SIGN_IN " Open", nullptr, false, exists)) {
            Choose(project.path);
         }
         if (ImGui::MenuItem(PKZL_ICON_X_CIRCLE " Remove from List")) {
            m_RecentProjects.Remove(project.path);
            m_SelectedProject.clear();
         }
         ImGui::Separator();
         if (ImGui::MenuItem(PKZL_ICON_TRASH " Delete Project...", nullptr, false, exists)) {
            m_ProjectToDelete = project.path;
            m_IsDeletePopupRequested = true;
         }
         ImGui::EndPopup();
      }
      DrawProjectCard(project, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), exists, isHovered);
   }

   ImGui::EndChild();
}


// The card is drawn over the selectable rather than as widgets of its own, so the whole card is
// one thing to click. The selectable's highlight shows as a frame around the thumbnail.
void
ProjectLauncher::DrawProjectCard(const RecentProject& project, const ImVec2 min, const ImVec2 max, const bool exists, const bool isHovered) {
   ImDrawList* drawList = ImGui::GetWindowDrawList();
   const float padding = 4_lp;
   const float rounding = 3_lp;
   const float lineHeight = ImGui::GetTextLineHeight();
   const ImVec2 imageMin(min.x + padding, min.y + padding);
   const ImVec2 imageMax(max.x - padding, max.y - 2.0f * lineHeight - 3.0f * padding);
   const ImVec2 imageSize(imageMax.x - imageMin.x, imageMax.y - imageMin.y);

   if (const Thumbnail* thumbnail = exists ? FindThumbnail(project.path) : nullptr) {
      // A picture of another shape, put there by hand, is cropped to fill the frame, keeping its
      // proportions.
      const float imageAspect = static_cast<float>(thumbnail->texture.GetWidth()) / static_cast<float>(thumbnail->texture.GetHeight());
      const float frameAspect = imageSize.x / imageSize.y;
      ImVec2 uv0(0.0f, 0.0f);
      ImVec2 uv1(1.0f, 1.0f);
      if (imageAspect > frameAspect) {
         const float crop = 0.5f * (1.0f - frameAspect / imageAspect);
         uv0.x = crop;
         uv1.x = 1.0f - crop;
      } else {
         const float crop = 0.5f * (1.0f - imageAspect / frameAspect);
         uv0.y = crop;
         uv1.y = 1.0f - crop;
      }
      drawList->AddImageRounded(thumbnail->image.GetId(), imageMin, imageMax, uv0, uv1, IM_COL32_WHITE, rounding);
   } else {
      // A folder in the middle of an empty frame, for a project without a thumbnail.
      drawList->AddRectFilled(imageMin, imageMax, ImGui::GetColorU32(Theme::Background2), rounding);
      const float iconSize = std::round(0.4f * imageSize.y);
      const ImVec2 iconPosition(std::round(imageMin.x + 0.5f * (imageSize.x - iconSize)), std::round(imageMin.y + 0.5f * (imageSize.y - iconSize)));
      const ImVec4 iconForeground = exists ? Theme::IconForeground : Theme::TextDisabled;
      const ImVec4 iconBackground = exists ? Theme::IconBackground : Theme::WithAlpha(Theme::TextDisabled, 0.3f);
      Widgets::DrawIcon(*drawList, iconPosition, iconSize, DuotoneIcons::FolderSimple, ImGui::GetColorU32(iconForeground), ImGui::GetColorU32(iconBackground));
   }

   // Muted text is too dark to read on the accent of the selected card, so there it is the text
   // color, faded.
   const bool isSelected = m_SelectedProject == project.path;
   const ImVec4 mutedColor = isSelected ? Theme::WithAlpha(Theme::Text, 0.7f) : Theme::TextMuted;
   const float left = min.x + padding;
   const float right = max.x - padding;
   const float nameY = imageMax.y + padding;
   const float lastOpenedY = nameY + lineHeight + padding;
   const std::string name = Filesystem::ToUtf8(project.path.filename());
   const std::string lastOpened = exists ? FormatLastOpened(project.lastOpened) : std::string("Not found");
   {
      const ScopedColor color(ImGuiCol_Text, exists ? Theme::Text : Theme::TextDisabled);
      ImGui::RenderTextEllipsis(drawList, ImVec2(left, nameY), ImVec2(right, nameY + lineHeight), right, name.c_str(), nullptr, nullptr);
   }
   {
      const ScopedColor color(ImGuiCol_Text, exists ? mutedColor : Theme::Warning);
      ImGui::RenderTextEllipsis(drawList, ImVec2(left, lastOpenedY), ImVec2(right, lastOpenedY + lineHeight), right, lastOpened.c_str(), nullptr, nullptr);
   }

   // Square, as the selectable's highlight is. Inset by half its thickness so that it is not
   // clipped at the list's edges.
   if (isHovered) {
      const float thickness = 2_lp;
      const float inset = 0.5f * thickness;
      drawList->AddRect(ImVec2(min.x + inset, min.y + inset), ImVec2(max.x - inset, max.y - inset), ImGui::GetColorU32(Theme::HoverOutline), 0.0f, thickness);
   }
}


void
ProjectLauncher::DrawActions() {
   const ImVec2 buttonSize(s_ActionsWidth * GetUiScale(), 0.0f);
   const ScopedStyle spacing(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 6_lp));
   // Labels start at the left, so that their icons line up down the column.
   const ScopedStyle align(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
   const ScopedStyle padding(ImGuiStyleVar_FramePadding, ImVec2(10_lp, 6_lp));
   ImGui::BeginGroup();
   {
      // Creating a project is the main thing to do here when there is nothing to open, so it
      // has the accent.
      const ScopedColor button(ImGuiCol_Button, Theme::Accent);
      const ScopedColor hovered(ImGuiCol_ButtonHovered, Theme::AccentHovered);
      const ScopedColor active(ImGuiCol_ButtonActive, Theme::AccentActive);
      if (ImGui::Button(PKZL_ICON_FOLDER_SIMPLE_PLUS "  New Project...", buttonSize)) {
         BeginNewProject();
      }
   }
   if (ImGui::Button(PKZL_ICON_FOLDER_OPEN "  Open Other...", buttonSize)) {
      m_Error.clear();
      m_DialogAction = DialogAction::OpenProject;
   }

   ImGui::Spacing();
   ImGui::Separator();
   ImGui::Spacing();

   const bool isSelected = !m_SelectedProject.empty();
   const bool exists = isSelected && AssetDatabase::IsProjectDirectory(m_SelectedProject);
   {
      const ScopedDisabled disabled(!exists);
      if (ImGui::Button(PKZL_ICON_SIGN_IN "  Open", buttonSize)) {
         Choose(m_SelectedProject);
      }
   }
   {
      const ScopedDisabled disabled(!isSelected);
      if (ImGui::Button(PKZL_ICON_X_CIRCLE "  Remove from List", buttonSize)) {
         m_RecentProjects.Remove(m_SelectedProject);
         m_SelectedProject.clear();
         m_Error.clear();
      }
   }
   {
      const ScopedDisabled disabled(!exists);
      if (ImGui::Button(PKZL_ICON_TRASH "  Delete Project...", buttonSize)) {
         m_ProjectToDelete = m_SelectedProject;
         m_IsDeletePopupRequested = true;
      }
   }
   ImGui::EndGroup();
}


void
ProjectLauncher::DrawNewProjectPopup() {
   CenterNextPopup();
   ImGui::SetNextWindowSize(ImVec2(520_lp, 0.0f));
   if (!ImGui::BeginPopupModal("New Project", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
      return;
   }

   ImGui::TextUnformatted("Name");
   if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
   }
   ImGui::SetNextItemWidth(-1.0f);
   Widgets::TextValue("##Name", m_NewProjectName);

   ImGui::TextUnformatted("Location");
   const float browseWidth = ImGui::CalcTextSize("Browse...").x + 2.0f * ImGui::GetStyle().FramePadding.x;
   ImGui::SetNextItemWidth(-(browseWidth + ImGui::GetStyle().ItemSpacing.x));
   Widgets::TextValue("##Location", m_NewProjectLocation);
   ImGui::SameLine();
   if (ImGui::Button("Browse...")) {
      m_DialogAction = DialogAction::ChooseNewProjectLocation;
   }

   // What will be created, or why it cannot be.
   std::string problem(CheckProjectName(m_NewProjectName));
   const std::filesystem::path location = Filesystem::FromUtf8(m_NewProjectLocation);
   const std::filesystem::path directory = location / Filesystem::FromUtf8(m_NewProjectName);
   if (problem.empty()) {
      std::error_code error;
      if (m_NewProjectLocation.empty() || !location.is_absolute()) {
         problem = "Choose a folder to create the project in.";
      } else if (std::filesystem::exists(directory, error) && !(std::filesystem::is_directory(directory, error) && std::filesystem::is_empty(directory, error))) {
         problem = "Something with that name is already there.";
      }
   }
   ImGui::Spacing();
   if (problem.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("Creates %s", Filesystem::ToUtf8(directory).c_str());
   } else {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("%s", problem.c_str());
   }
   ImGui::Spacing();

   const bool isCreateRequested = (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) && problem.empty();
   {
      const ScopedDisabled disabled(!problem.empty());
      if (ImGui::Button("Create", ImVec2(90_lp, 0.0f)) || isCreateRequested) {
         try {
            AssetDatabase::CreateProject(directory);
            ScriptProject::Create(directory);
            PKZL_LOG_INFO("Created project '{}'", Filesystem::ToUtf8(directory));
            ImGui::CloseCurrentPopup();
            Choose(directory);
         } catch (const std::exception& e) {
            m_Error = e.what();
            ImGui::CloseCurrentPopup();
         }
      }
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel", ImVec2(90_lp, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndPopup();
}


// Deleting a project removes its folder, and everything in it, for good: it does not go to the
// recycle bin, which has no portable API. The popup says so, and the default button is
// Cancel. Only folders that are projects can be deleted, so a stale list entry that now names
// some other folder cannot be used to delete it.
void
ProjectLauncher::DrawDeletePopup() {
   CenterNextPopup();
   ImGui::SetNextWindowSize(ImVec2(460_lp, 0.0f));
   if (!ImGui::BeginPopupModal("Delete Project", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
      return;
   }

   ImGui::TextWrapped("Delete the project '%s', and every file in it?", Filesystem::ToUtf8(m_ProjectToDelete.filename()).c_str());
   {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("%s", Filesystem::ToUtf8(m_ProjectToDelete).c_str());
   }
   {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("The files are deleted permanently. This cannot be undone.");
   }
   ImGui::Spacing();

   {
      const ScopedColor button(ImGuiCol_Button, Theme::Error);
      const ScopedColor hovered(ImGuiCol_ButtonHovered, Theme::WithAlpha(Theme::Error, 0.85f));
      if (ImGui::Button("Delete", ImVec2(90_lp, 0.0f))) {
         DeleteProject(m_ProjectToDelete);
         ImGui::CloseCurrentPopup();
      }
   }
   ImGui::SameLine();
   if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
   }
   if (ImGui::Button("Cancel", ImVec2(90_lp, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndPopup();
}


// Native dialogs block until closed, so they are shown here, after the UI has been built, as
// the editor does (see Editor::RunFileAction).
void
ProjectLauncher::RunDialogAction() {
   const DialogAction action = std::exchange(m_DialogAction, DialogAction::None);
   if (action == DialogAction::None) {
      return;
   }

   try {
      switch (action) {
         case DialogAction::OpenProject: {
            const std::filesystem::path start = m_SelectedProject.empty() ? GetDefaultProjectLocation(m_RecentProjects) : m_SelectedProject.parent_path();
            if (const auto path = m_FileDialogs.PickFolder(start)) {
               Choose(*path);
            }
            break;
         }
         case DialogAction::ChooseNewProjectLocation:
            if (const auto path = m_FileDialogs.PickFolder(Filesystem::FromUtf8(m_NewProjectLocation))) {
               m_NewProjectLocation = Filesystem::ToUtf8(*path);
            }
            break;
         case DialogAction::None:
            break;
      }
   } catch (const std::exception& e) {
      m_Error = e.what();
   }
   ClearImGuiInput();
}


void
ProjectLauncher::Choose(const std::filesystem::path& path) {
   if (!AssetDatabase::IsProjectDirectory(path)) {
      m_Error = std::format("'{}' is not a project: it has no Assets folder", Filesystem::ToUtf8(path));
      return;
   }
   m_ChosenProject = path;
}


void
ProjectLauncher::BeginNewProject() {
   m_Error.clear();
   m_NewProjectName.clear();
   if (m_NewProjectLocation.empty()) {
      m_NewProjectLocation = Filesystem::ToUtf8(GetDefaultProjectLocation(m_RecentProjects));
   }
   m_IsNewProjectPopupRequested = true;
}


void
ProjectLauncher::DeleteProject(const std::filesystem::path& path) {
   m_Error.clear();
   if (!AssetDatabase::IsProjectDirectory(path)) {
      m_Error = std::format("'{}' is not a project, so it was not deleted", Filesystem::ToUtf8(path));
      return;
   }
   std::error_code error;
   std::filesystem::remove_all(path, error);
   if (error) {
      // remove_all may have deleted some files before it failed. The project stays in the list,
      // so the user can see what is left.
      m_Error = std::format("Failed to delete '{}': {}", Filesystem::ToUtf8(path), error.message());
      PKZL_LOG_ERROR("{}", m_Error);
      return;
   }
   PKZL_LOG_INFO("Deleted project '{}'", Filesystem::ToUtf8(path));
   m_RecentProjects.Remove(path);
   if (m_SelectedProject == path) {
      m_SelectedProject.clear();
   }
}

}
