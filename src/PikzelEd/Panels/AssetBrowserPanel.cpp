#include "PikzelEd/Panels/AssetBrowserPanel.h"
#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <algorithm>
#include <cstring>
#include <format>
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
            ImGui::TextWrapped("No assets. Put glTF models (.gltf, .glb) and HDR panoramas (.hdr) in the project's Assets folder.");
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
   }
   if (std::exchange(m_IsApplyRequested, false)) {
      m_Database.SetImportSettings(m_EditedSettingsSource, m_EditedSettings);
      m_ReimportRequest = m_EditedSettingsSource;
   }
   if (const std::optional<AssetId> source = std::exchange(m_ReimportRequest, std::nullopt)) {
      m_OnCompiled(m_Database.Compile(*source));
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

   if (source->importer != AssetImporter::Gltf) {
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

   const bool isEdited = m_EditedSettings != source->settings;
   {
      const ScopedDisabled disabled(!isEdited);
      if (ImGui::Button("Apply")) {
         m_IsApplyRequested = true;
      }
      ImGui::SameLine();
      if (ImGui::Button("Revert")) {
         m_EditedSettings = source->settings;
      }
   }
   ImGui::SameLine();
   if (ImGui::Button("Reimport")) {
      m_ReimportRequest = source->id;
   }
}

}
