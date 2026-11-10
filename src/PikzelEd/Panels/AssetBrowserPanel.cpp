#include "PikzelEd/Panels/AssetBrowserPanel.h"
#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <exception>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel {

// A folder of the Assets folder, as the tree shows it: its subfolders, and the sources and graph
// files directly in it, each in path order.
//
// The tree is rebuilt from the database's list of sources every frame. That is cheap for the
// few hundred sources of a typical project, and means the panel never holds on to a view of
// the database that a refresh could make out of date.
struct AssetBrowserPanel::Folder {
   std::string name;
   // A std::vector, rather than a map by name, because it may hold the incomplete type Folder.
   std::vector<Folder> folders;
   std::vector<const AssetSource*> sources;
   std::vector<const std::filesystem::path*> graphs;
};

namespace {

// The folder of the tree for a path relative to the Assets folder, created if need be.
AssetBrowserPanel::Folder& FindFolder(AssetBrowserPanel::Folder& root, const std::filesystem::path& path) {
   AssetBrowserPanel::Folder* folder = &root;
   for (const std::filesystem::path& part : path.parent_path()) {
      const std::string name = Filesystem::ToUtf8(part);
      auto found = std::ranges::find(folder->folders, name, &AssetBrowserPanel::Folder::name);
      if (found == folder->folders.end()) {
         found = folder->folders.insert(folder->folders.end(), {.name = name});
      }
      folder = &*found;
   }
   return *folder;
}


// Sources and graph files go into the folders of their paths. Both lists are ordered by path,
// so folders are added in order, although a folder holding only graph files comes after those
// holding sources.
AssetBrowserPanel::Folder BuildFolderTree(const std::vector<AssetSource>& sources, const std::vector<std::filesystem::path>& graphs) {
   AssetBrowserPanel::Folder root;
   for (const AssetSource& source : sources) {
      FindFolder(root, source.path).sources.push_back(&source);
   }
   for (const std::filesystem::path& graph : graphs) {
      FindFolder(root, graph).graphs.push_back(&graph);
   }
   return root;
}


// The flags every row of the tree shares: the same look as the hierarchy's tree.
constexpr ImGuiTreeNodeFlags s_RowFlags = ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_DrawLinesToNodes | ImGuiTreeNodeFlags_FramePadding;


// Makes the rows of the tree touch, as in the hierarchy (see HierarchyPanel::DrawEntity): the
// vertical item spacing becomes padding inside each row, which keeps the same row pitch but
// leaves no gaps between rows, which would otherwise look like breaks in the highlight of a
// hovered or selected row. Held while a row's items are drawn, including any text after the
// node on the same line, since the spacing in force when a line's last item is drawn sets the
// gap below it. Not held while a row's popup or drag tooltip is drawn, which keep the usual
// spacing.
class ScopedTreeRowStyle {
public:
   ScopedTreeRowStyle()
   : m_Padding(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, ImGui::GetStyle().ItemSpacing.y * 0.5f))
   , m_Spacing(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f)) {}

private:
   ScopedStyle m_Padding;
   ScopedStyle m_Spacing;
};


// Makes the last item a drag source for asset id, showing label while it is dragged.
void DragAsset(const AssetId id, const std::string& label) {
   if (ImGui::BeginDragDropSource()) {
      ImGui::SetDragDropPayload(AssetPayloadType, &id, sizeof(id));
      ImGui::TextUnformatted(label.c_str());
      ImGui::EndDragDropSource();
   }
}


// Whether an asset of this type can be dragged anywhere: a model into the scene, an
// environment or clip onto the component that uses it.
bool IsDraggable(const AssetType type) {
   return type == AssetType::Model || type == AssetType::Environment || type == AssetType::Clip;
}


// The asset that dragging a source drags: its main asset (its model, or its environment), if
// that can be dragged.
const AssetInfo* FindDraggableAsset(const AssetSource& source) {
   if (!source.assets.empty() && IsDraggable(source.assets.front().type)) {
      return &source.assets.front();
   }
   return nullptr;
}


// The joint whose movement becomes root motion, chosen from the model's joints, indented to
// show the hierarchy. A joint named in the settings but not in the list (the model has not
// compiled, or no longer has it) is still shown, so that it is not lost by opening the combo.
void DrawRootJointRow(std::string& joint, const std::span<const AssetBrowserPanel::JointChoice> joints) {
   Widgets::Row("Joint");
   const bool isKnown = joint.empty() || std::ranges::contains(joints, joint, &AssetBrowserPanel::JointChoice::name);
   std::string preview = joint.empty() ? "(none)" : joint;
   if (!isKnown) {
      preview += " (not found)";
   }
   ImGui::SetNextItemWidth(-FLT_MIN);
   if (ImGui::BeginCombo("##Joint", preview.c_str(), ImGuiComboFlags_HeightLarge)) {
      if (ImGui::Selectable("(none)", joint.empty())) {
         joint.clear();
      }
      for (const AssetBrowserPanel::JointChoice& choice : joints) {
         const ScopedId id(choice.name.c_str());
         const std::string label = std::format("{:{}}{}", "", choice.depth * 2, choice.name);
         const bool isSelected = choice.name == joint;
         if (ImGui::Selectable(label.c_str(), isSelected)) {
            joint = choice.name;
         }
         if (isSelected) {
            ImGui::SetItemDefaultFocus();
         }
      }
      ImGui::EndCombo();
   }
   ImGui::SetItemTooltip("The joint whose movement moves the character: usually the topmost joint (often called root), or the hips if there is nothing above them. None for no root motion.");
}


// Rows for root motion settings, in a PropertyTable.
void DrawRootMotionRows(RootMotionSettings& settings, const std::span<const AssetBrowserPanel::JointChoice> joints) {
   DrawRootJointRow(settings.joint, joints);

   Widgets::Row("Translation");
   {
      const ScopedId id("Translation");
      std::array<bool, 3>& axes = settings.mask.translationAxes;
      ImGui::Checkbox("X", &axes[0]);
      ImGui::SameLine();
      ImGui::Checkbox("Y", &axes[1]);
      ImGui::SameLine();
      ImGui::Checkbox("Z", &axes[2]);
   }
   ImGui::SetItemTooltip("Which axes of the joint's movement, in model space, move the character. Usually X and Z, leaving the vertical in the pose.");

   static constexpr std::array<const char*, 3> rotations = {"None", "Yaw", "Full"};
   int rotation = static_cast<int>(settings.mask.rotation);
   if (Widgets::Combo("Rotation", rotation, rotations)) {
      settings.mask.rotation = static_cast<RootMotionRotation>(rotation);
   }
   ImGui::SetItemTooltip("How much of the joint's turning turns the character: none, its turning about the up axis, or all of it.");

   Widgets::Checkbox("Discard", settings.isDiscarded);
   ImGui::SetItemTooltip("Take the movement out and throw it away, so that the clip plays in place.");
}


// One clip's settings: its own root motion, if it overrides the model's, and its events.
void DrawClipSettingsRows(ClipImportSettings& settings, const RootMotionSettings& modelRootMotion, const std::span<const AssetBrowserPanel::JointChoice> joints) {
   if (const PropertyTable table("Clip"); table) {
      bool hasOwnRootMotion = settings.rootMotion.has_value();
      if (Widgets::Checkbox("Own Root Motion", hasOwnRootMotion)) {
         settings.rootMotion = hasOwnRootMotion ? std::optional(modelRootMotion) : std::nullopt;
      }
      ImGui::SetItemTooltip("Root motion settings of its own, rather than the model's.");
      if (settings.rootMotion) {
         DrawRootMotionRows(*settings.rootMotion, joints);
      }
   }

   // Events: a name and a time each.
   std::optional<std::size_t> removed;
   for (std::size_t i = 0; i < settings.events.size(); ++i) {
      const ScopedId id(static_cast<int>(i));
      ClipEvent& event = settings.events[i];
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
      ImGui::InputTextWithHint("##Name", "Event name", &event.name);
      ImGui::SameLine();
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
      ImGui::DragFloat("##Time", &event.time, 0.01f, 0.0f, 1000.0f, "%.2f s");
      ImGui::SameLine();
      if (ImGui::Button("X", {ImGui::GetFrameHeight(), 0.0f})) {
         removed = i;
      }
      ImGui::SetItemTooltip("Remove the event");
   }
   if (removed) {
      settings.events.erase(settings.events.begin() + static_cast<std::ptrdiff_t>(*removed));
   }
   if (ImGui::Button("Add Event")) {
      settings.events.push_back({.name = std::format("Event {}", settings.events.size() + 1)});
   }
}
}


// A drop the target cannot take, an asset of another type or one that no longer exists, is
// claimed without highlighting and shows a "not allowed" cursor, as an entity dropped
// somewhere it cannot go does in the hierarchy.
std::optional<AssetId> AcceptAssetDrop(const AssetDatabase& database, const AssetType type) {
   const ImGuiPayload* peek = ImGui::AcceptDragDropPayload(AssetPayloadType, ImGuiDragDropFlags_AcceptPeekOnly);
   if (peek == nullptr) {
      return {};
   }
   AssetId id;
   std::memcpy(&id, peek->Data, sizeof(id));
   const AssetInfo* asset = database.FindAsset(id);
   if (asset == nullptr || asset->type != type) {
      ImGui::AcceptDragDropPayload(AssetPayloadType, ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
      ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
      return {};
   }
   const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(AssetPayloadType);
   if (payload != nullptr && payload->IsDelivery()) {
      return id;
   }
   return {};
}


AssetBrowserPanel::AssetBrowserPanel(AssetDatabase& database, CompileCallback onCompiled, OpenGraphCallback onOpenGraph)
: Panel("Assets")
, m_Database(database)
, m_OnCompiled(std::move(onCompiled))
, m_OnOpenGraph(std::move(onOpenGraph)) {
   RefreshGraphFiles();
}


void AssetBrowserPanel::RefreshGraphFiles() {
   m_GraphFiles.clear();
   std::error_code error;
   const std::filesystem::path& assets = m_Database.GetAssetsDirectory();
   for (auto entry = std::filesystem::recursive_directory_iterator(assets, error); !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error)) {
      if (entry->is_regular_file() && entry->path().extension() == GraphFileExtension) {
         m_GraphFiles.push_back(entry->path().lexically_relative(assets));
      }
   }
   if (error) {
      PKZL_LOG_WARN("Could not look for graph files in '{}': {}", Filesystem::ToUtf8(assets), error.message());
   }
   std::ranges::sort(m_GraphFiles);
}


// Compiling and refreshing change the database's list of sources, which the tree is drawn
// from, so buttons and menus only note what was asked for, and it is done once the panel has
// been drawn.
void AssetBrowserPanel::OnImGui(EditorContext&) {
   if (ImGui::Button("Refresh")) {
      m_IsRefreshRequested = true;
   }
   ImGui::SetItemTooltip("Look for new, changed and removed files in the Assets folder, and compile what changed. The editor also does this whenever its window regains focus.");
   if (const std::size_t orphanCount = m_Database.GetOrphanedMetaFiles().size(); orphanCount > 0) {
      ImGui::SameLine();
      {
         const ScopedColor color(ImGuiCol_Text, Theme::Warning);
         ImGui::AlignTextToFramePadding();
         ImGui::Text("%zu orphaned .meta file%s", orphanCount, orphanCount == 1 ? "" : "s");
      }
      if (ImGui::BeginItemTooltip()) {
         ImGui::TextUnformatted("These .meta files have no source file beside them. If the source was moved, move its .meta with it to keep its id, and every reference to its assets.");
         for (const std::filesystem::path& path : m_Database.GetOrphanedMetaFiles()) {
            ImGui::BulletText("%s", Filesystem::ToUtf8(path).c_str());
         }
         ImGui::EndTooltip();
      }
   }

   const ImGuiTableFlags tableFlags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
   if (ImGui::BeginTable("AssetBrowser", 2, tableFlags, ImGui::GetContentRegionAvail())) {
      ImGui::TableSetupColumn("Tree", ImGuiTableColumnFlags_WidthStretch, 0.6f);
      ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 0.4f);
      ImGui::TableNextRow();

      ImGui::TableNextColumn();
      if (ImGui::BeginChild("Tree")) {
         if (m_Database.GetSources().empty() && m_GraphFiles.empty()) {
            const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
            ImGui::TextWrapped("No assets. Put glTF models (.gltf, .glb), FBX models (.fbx) and HDR panoramas (.hdr) in the project's Assets folder.");
         }
         DrawFolder(BuildFolderTree(m_Database.GetSources(), m_GraphFiles));
      }
      ImGui::EndChild();

      ImGui::TableNextColumn();
      if (ImGui::BeginChild("Details")) {
         DrawDetails();
      }
      ImGui::EndChild();

      ImGui::EndTable();
   }

   if (std::exchange(m_IsRefreshRequested, false)) {
      RefreshGraphFiles();
      m_Database.Refresh();
      m_OnCompiled(m_Database.CompileStale());
      m_JointsSource = {};
   }
   if (std::exchange(m_IsApplyRequested, false)) {
      m_Database.SetImportSettings(m_EditedSettingsSource, m_EditedSettings);
      m_ReimportRequest = m_EditedSettingsSource;
   }
   if (const std::optional<AssetId> source = std::exchange(m_ReimportRequest, std::nullopt)) {
      m_OnCompiled(m_Database.Compile(*source));
      // The skeletons may have changed.
      m_JointsSource = {};
   }
}


void AssetBrowserPanel::DrawFolder(const Folder& folder) {
   const ImGuiTreeNodeFlags folderFlags = s_RowFlags | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_DefaultOpen;
   for (const Folder& subfolder : folder.folders) {
      bool isOpen = false;
      {
         const ScopedTreeRowStyle rowStyle;
         isOpen = ImGui::TreeNodeEx(subfolder.name.c_str(), folderFlags);
      }
      if (isOpen) {
         DrawFolder(subfolder);
         ImGui::TreePop();
      }
   }
   for (const AssetSource* source : folder.sources) {
      DrawSource(*source);
   }
   for (const std::filesystem::path* graph : folder.graphs) {
      DrawGraphFile(*graph);
   }
}


void AssetBrowserPanel::DrawGraphFile(const std::filesystem::path& path) {
   const ScopedId id(&path);
   const std::string label = Filesystem::ToUtf8(path.filename());
   {
      const ScopedTreeRowStyle rowStyle;
      ImGui::TreeNodeEx("##Graph", s_RowFlags | ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s", label.c_str());
   }
   if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      m_OnOpenGraph(m_Database.GetAssetsDirectory() / path);
   }
   ImGui::SetItemTooltip("Double-click to open the graph");
   const ScopedTreeRowStyle rowStyle;
   ImGui::SameLine();
   const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
   ImGui::TextUnformatted("Graph");
}


void AssetBrowserPanel::DrawSource(const AssetSource& source) {
   const ScopedId id(&source);
   ImGuiTreeNodeFlags flags = s_RowFlags | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
   if (source.assets.empty()) {
      flags |= ImGuiTreeNodeFlags_Leaf;
   }
   if (source.id == m_SelectedSource) {
      flags |= ImGuiTreeNodeFlags_Selected;
   }
   const std::string label = Filesystem::ToUtf8(source.path.filename());
   bool isOpen = false;
   {
      const ScopedTreeRowStyle rowStyle;
      isOpen = ImGui::TreeNodeEx("##Source", flags, "%s", label.c_str());
   }
   if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
      m_SelectedSource = source.id;
   }
   if (const AssetInfo* asset = FindDraggableAsset(source)) {
      DragAsset(asset->id, label);
   }
   if (ImGui::BeginPopupContextItem("SourceMenu")) {
      if (ImGui::MenuItem("Reimport")) {
         m_ReimportRequest = source.id;
      }
      ImGui::EndPopup();
   }

   // A source that is not compiled says so after its name. A failed one may still have the
   // assets of its last successful compile, which stay usable.
   if (source.state != AssetSourceState::Compiled) {
      const ScopedTreeRowStyle rowStyle;
      ImGui::SameLine();
      const bool isFailed = source.state == AssetSourceState::Failed;
      const ScopedColor color(ImGuiCol_Text, isFailed ? Theme::Error : Theme::Warning);
      ImGui::TextUnformatted(isFailed ? "(failed)" : "(not compiled)");
      if (isFailed) {
         ImGui::SetItemTooltip("%s", source.error.c_str());
      }
   }

   if (!isOpen) {
      return;
   }
   for (const AssetInfo& asset : source.assets) {
      const ScopedId assetId(&asset);
      {
         const ScopedTreeRowStyle rowStyle;
         ImGui::TreeNodeEx("##Asset", s_RowFlags | ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s", asset.name.c_str());
      }
      if (IsDraggable(asset.type)) {
         DragAsset(asset.id, asset.name);
      }
      ImGui::SetItemTooltip("%s %s", GetAssetTypeName(asset.type).data(), std::format("{}", asset.id).c_str());
      const ScopedTreeRowStyle rowStyle;
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted(GetAssetTypeName(asset.type).data());
   }
   ImGui::TreePop();
}


void AssetBrowserPanel::LoadJoints(const AssetSource& source) {
   if (m_JointsSource == source.id) {
      return;
   }
   m_JointsSource = source.id;
   m_Joints.clear();
   // A model with several skeletons lists the joints of each, a name shared between them once.
   for (const AssetInfo& asset : source.assets) {
      if (asset.type != AssetType::Skeleton) {
         continue;
      }
      try {
         const SkeletonAsset skeletonAsset = ReadAssetFile<SkeletonAsset>(m_Database.GetCompiledDirectory(), asset.id);
         const Skeleton& skeleton = skeletonAsset.skeleton;
         const std::span<const uint16_t> parents = skeleton.GetParents();
         std::vector<uint32_t> depths(skeleton.GetJointCount(), 0);
         for (uint32_t joint = 0; joint < skeleton.GetJointCount(); ++joint) {
            // Parents come before their children, so a parent's depth is already known.
            depths[joint] = parents[joint] == NoParent ? 0 : depths[parents[joint]] + 1;
            const std::string& name = skeleton.GetJointNames()[joint];
            if (!std::ranges::contains(m_Joints, name, &JointChoice::name)) {
               m_Joints.push_back({.name = name, .depth = depths[joint]});
            }
         }
      } catch (const std::exception& e) {
         PKZL_LOG_WARN("Cannot list the joints of '{}': {}", asset.name, e.what());
      }
   }
}


// Root motion for the whole model, and settings for each of its clips. Clips are listed from
// the last compile, so a model must have compiled once before its clips can be set up.
void AssetBrowserPanel::DrawClipSettings(const AssetSource& source) {
   const auto isClip = [](const AssetInfo& asset) {
      return asset.type == AssetType::Clip;
   };
   if (std::ranges::none_of(source.assets, isClip) && m_EditedSettings.clips.empty()) {
      return;
   }
   LoadJoints(source);

   if (ImGui::TreeNodeEx("Root Motion", ImGuiTreeNodeFlags_DefaultOpen)) {
      if (const PropertyTable table("RootMotion"); table) {
         DrawRootMotionRows(m_EditedSettings.rootMotion, m_Joints);
      }
      ImGui::TreePop();
   }

   if (ImGui::TreeNode("Clips")) {
      for (const AssetInfo& asset : source.assets | std::views::filter(isClip)) {
         // A clip's settings are kept only while there is something in them, so that the
         // .meta lists only the clips that have been set up.
         const auto existing = m_EditedSettings.clips.find(asset.name);
         ClipImportSettings settings = existing != m_EditedSettings.clips.end() ? existing->second : ClipImportSettings{};
         const bool isSet = settings != ClipImportSettings{};
         // A clip with settings of its own is marked; the ### keeps its id the same either way.
         const std::string label = std::format("{}{}###{}", asset.name, isSet ? " *" : "", asset.name);
         if (ImGui::TreeNode(label.c_str())) {
            DrawClipSettingsRows(settings, m_EditedSettings.rootMotion, m_Joints);
            ImGui::TreePop();
         }
         if (settings != ClipImportSettings{}) {
            m_EditedSettings.clips[asset.name] = std::move(settings);
         } else if (existing != m_EditedSettings.clips.end()) {
            m_EditedSettings.clips.erase(existing);
         }
      }
      ImGui::TreePop();
   }
}


void AssetBrowserPanel::DrawDetails() {
   const AssetSource* source = m_SelectedSource.IsNull() ? nullptr : m_Database.FindSource(m_SelectedSource);
   if (source == nullptr) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("Select a source file to see its import settings. Drag a model into the viewport or the hierarchy to add it to the scene, or a panorama onto an Environment's Panorama to light it.");
      return;
   }

   // The settings shown are a copy, edited freely and written to the source only when
   // applied. A different source being selected starts the copy afresh.
   if (m_EditedSettingsSource != source->id) {
      m_EditedSettingsSource = source->id;
      m_EditedSettings = source->settings;
   }

   ImGui::TextUnformatted(Filesystem::ToUtf8(source->path.generic_u8string()).c_str());
   switch (source->state) {
      case AssetSourceState::Compiled:
         ImGui::TextDisabled("Compiled, %zu assets", source->assets.size());
         break;
      case AssetSourceState::Stale: {
         const ScopedColor color(ImGuiCol_Text, Theme::Warning);
         ImGui::TextUnformatted("Not compiled since it last changed");
         break;
      }
      case AssetSourceState::Failed: {
         const ScopedColor color(ImGuiCol_Text, Theme::Error);
         ImGui::TextWrapped("Failed to compile: %s", source->error.c_str());
         break;
      }
   }
   ImGui::Spacing();

   if (!IsModelImporter(source->importer)) {
      ImGui::TextDisabled("No import settings");
      if (ImGui::Button("Reimport")) {
         m_ReimportRequest = source->id;
      }
      return;
   }

   if (const PropertyTable table("ImportSettings"); table) {
      Widgets::Float("Scale", m_EditedSettings.scale, {.speed = 0.01f, .min = 0.0001f, .max = 10000.0f});
      Widgets::Checkbox("Import Lights", m_EditedSettings.isLightImportEnabled);
      Widgets::Float("Clip Sample Rate", m_EditedSettings.clipSampleRate, {.speed = 0.5f, .min = 1.0f, .max = 1000.0f, .format = "%.0f fps"});
      ImGui::SetItemTooltip("How many frames a second animations are resampled at to make clips.");
   }
   DrawClipSettings(*source);

   // Changed settings are applied (saved to the .meta file, then reimported with) or reverted.
   // Unchanged, the source can be reimported with the settings it has. Only one or the other
   // is offered, so that there is no reimporting that quietly ignores changes not yet applied.
   ImGui::Spacing();
   if (m_EditedSettings != source->settings) {
      if (ImGui::Button("Apply & Reimport")) {
         m_IsApplyRequested = true;
      }
      ImGui::SetItemTooltip("Save these settings to the source's .meta file, and reimport it with them.");
      ImGui::SameLine();
      if (ImGui::Button("Revert")) {
         m_EditedSettings = source->settings;
      }
      ImGui::SetItemTooltip("Go back to the saved settings.");
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextUnformatted("Not applied");
   } else {
      if (ImGui::Button("Reimport")) {
         m_ReimportRequest = source->id;
      }
      ImGui::SetItemTooltip("Import the source again with its saved settings.");
   }
}

}
