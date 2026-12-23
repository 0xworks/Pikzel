#include "PikzelEd/Panels/ScriptsPanel.h"

#include "Pikzel/Core/Filesystem.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Widgets.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <exception>
#include <utility>

namespace Pikzel {

namespace {

constexpr const char* NewScriptPopup = "New Script";

}


ScriptsPanel::ScriptsPanel(const ScriptProject& project, Callbacks callbacks)
: Panel("Scripts", PKZL_ICON_FILE_C_SHARP)
, m_Project(project)
, m_Callbacks(std::move(callbacks)) {
   Refresh();
}


void
ScriptsPanel::Refresh() {
   m_Files.clear();
   const std::filesystem::path scripts = m_Project.GetScriptsDirectory();
   for (const std::filesystem::path& path : m_Project.FindSourceFiles()) {
      m_Files.push_back({.path = path, .label = Filesystem::ToUtf8(path.lexically_relative(scripts).generic_u8string())});
   }
   // One pass over the sources finds every class; each is filed under its file.
   for (ScriptClassDeclaration& declaration : m_Project.FindClasses()) {
      const auto file = std::ranges::find(m_Files, declaration.location.file, &SourceFile::path);
      if (file != m_Files.end()) {
         file->classes.push_back(std::move(declaration));
      }
   }
}


void
ScriptsPanel::RequestNewScript() {
   SetOpen(true);
   m_IsNewScriptRequested = true;
}


void
ScriptsPanel::OnImGui(EditorContext& context) {
   if (ImGui::Button(PKZL_ICON_FILE_C_SHARP " New Script...")) {
      m_IsNewScriptRequested = true;
   }
   ImGui::SameLine();
   if (ImGui::Button(PKZL_ICON_BRACKETS_CURLY " Open Project")) {
      m_Callbacks.onOpenProject();
   }
   ImGui::SetItemTooltip("Open the scripts' C# project in the code editor (Scripts > Code Editor)");
   ImGui::SameLine();
   const bool isBuilding = m_Project.GetBuilder().IsBuilding();
   {
      const ScopedDisabled disabled(isBuilding);
      if (ImGui::Button(PKZL_ICON_HAMMER " Build")) {
         m_Callbacks.onBuild();
      }
   }
   ImGui::SetItemTooltip("Build the scripts now. The editor builds them by itself whenever a file in the Scripts folder is saved, and reloads them, while playing too.");
   ImGui::SameLine();
   if (ImGui::Button(PKZL_ICON_ARROWS_CLOCKWISE " Refresh")) {
      Refresh();
   }
   if (isBuilding) {
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted("Building...");
   }
   ImGui::Separator();

   if (m_Files.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped(m_Project.Exists() ? "The Scripts folder has no .cs files. New Script adds one." : "This project has no scripts. New Script adds a Scripts folder, with a C# project and an example script.");
   } else if (context.scriptClasses.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("The scripts have not been built, or failed to build: see the console.");
   }

   if (ImGui::BeginChild("Files")) {
      for (const SourceFile& file : m_Files) {
         DrawFile(file, context);
      }
   }
   ImGui::EndChild();

   if (std::exchange(m_IsNewScriptRequested, false)) {
      m_NewScriptName.clear();
      m_NewScriptError.clear();
      ImGui::OpenPopup(NewScriptPopup);
   }
   DrawNewScriptDialog();
}


void
ScriptsPanel::DrawFile(const SourceFile& file, const EditorContext& context) {
   const ScopedId id(file.label.c_str());
   ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_DrawLinesToNodes | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen;
   if (file.classes.empty()) {
      flags |= ImGuiTreeNodeFlags_Leaf;
   }
   const bool isOpen = ImGui::TreeNodeEx("##File", flags, "%s", file.label.c_str());
   if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      m_Callbacks.onOpen({.file = file.path});
   }
   ImGui::SetItemTooltip("%s\nDouble-click to open it in the code editor.", Filesystem::ToUtf8(file.path).c_str());
   if (!isOpen) {
      return;
   }
   for (const ScriptClassDeclaration& declaration : file.classes) {
      const ScopedId classId(&declaration);
      const bool isScriptClass = std::ranges::contains(context.scriptClasses, declaration.fullName);
      {
         const ScopedColor color(ImGuiCol_Text, isScriptClass ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : Theme::TextMuted);
         ImGui::TreeNodeEx("##Class", ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s", declaration.fullName.c_str());
      }
      if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
         m_Callbacks.onOpen(declaration.location);
      }
      if (isScriptClass) {
         ImGui::SetItemTooltip("A script class: choose it for an entity's Script component.\nDouble-click to open it at line %u.", declaration.location.line);
      } else {
         ImGui::SetItemTooltip("Not a script class in the built scripts (not a public subclass of Pikzel.Script, or not built yet).\nDouble-click to open it at line %u.", declaration.location.line);
      }
   }
   ImGui::TreePop();
}


void
ScriptsPanel::DrawNewScriptDialog() {
   if (!ImGui::BeginPopupModal(NewScriptPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      return;
   }
   ImGui::TextUnformatted("A new script, deriving from Pikzel.Script, in the Scripts folder.");
   if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
   }
   ImGui::SetNextItemWidth(ImGui::GetFontSize() * 20.0f);
   const bool isEntered = Widgets::TextValue("##Name", m_NewScriptName, "Class name, such as PlayerController", ImGuiInputTextFlags_EnterReturnsTrue).isChanged;
   if (ImGui::IsItemEdited()) {
      m_NewScriptError.clear();
   }
   const bool isValid = ScriptProject::IsValidClassName(m_NewScriptName);
   if (!m_NewScriptError.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::Error);
      ImGui::TextUnformatted(m_NewScriptError.c_str());
   } else if (!m_NewScriptName.empty() && !isValid) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextUnformatted("Not a C# class name: use letters, digits and _, not starting with a digit.");
   }

   bool isCreateRequested = isEntered && isValid;
   {
      const ScopedDisabled disabled(!isValid);
      isCreateRequested |= ImGui::Button("Create");
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      ImGui::CloseCurrentPopup();
   }
   if (isCreateRequested) {
      try {
         const std::filesystem::path path = m_Project.CreateScript(m_NewScriptName);
         ImGui::CloseCurrentPopup();
         Refresh();
         m_Callbacks.onCreated(path);
      } catch (const std::exception& e) {
         m_NewScriptError = e.what();
      }
   }
   ImGui::EndPopup();
}

}
