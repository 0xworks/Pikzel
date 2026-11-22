#include "PikzelEd/Panels/AssetBrowserPanel.h"
#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/BoneMaskFile.h"
#include "Pikzel/Asset/MaterialFile.h"
#include "Pikzel/Asset/RagdollFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "PikzelEd/RagdollMeshes.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel {

// A folder of the Assets folder, as the tree shows it: its subfolders, and the sources directly
// in it, each in path order.
//
// The tree is rebuilt from the database's list of sources every frame. That is cheap for the
// few hundred sources of a typical project, and means the panel never holds on to a view of
// the database that a refresh could make out of date.
struct AssetBrowserPanel::Folder {
   std::string name;
   // A std::vector, rather than a map by name, because it may hold the incomplete type Folder.
   std::vector<Folder> folders;
   std::vector<const AssetSource*> sources;
};

namespace {

// The icons (see Icons.h) beside a source file in the tree, by the importer that reads it, and
// beside each asset compiled from it, by its type.
const char*
GetImporterIcon(const AssetImporter importer) {
   switch (importer) {
      case AssetImporter::Gltf:
      case AssetImporter::Fbx:
         return PKZL_ICON_CUBE;
      case AssetImporter::Hdr:
         return PKZL_ICON_SUN_HORIZON;
      case AssetImporter::Graph:
         return PKZL_ICON_GRAPH;
      case AssetImporter::Mask:
         return PKZL_ICON_CIRCLE_HALF;
      case AssetImporter::Material:
         return PKZL_ICON_PALETTE;
      case AssetImporter::Ragdoll:
         return PKZL_ICON_PERSON_SIMPLE;
   }
   return PKZL_ICON_FILE;
}


const char*
GetAssetTypeIcon(const AssetType type) {
   switch (type) {
      case AssetType::Texture:
         return PKZL_ICON_IMAGE;
      case AssetType::Material:
         return PKZL_ICON_PALETTE;
      case AssetType::Mesh:
         return PKZL_ICON_POLYGON;
      case AssetType::Model:
         return PKZL_ICON_CUBE;
      case AssetType::Environment:
         return PKZL_ICON_SUN_HORIZON;
      case AssetType::Skeleton:
         return PKZL_ICON_BONE;
      case AssetType::Clip:
         return PKZL_ICON_FILM_STRIP;
      case AssetType::AnimationGraph:
         return PKZL_ICON_GRAPH;
      case AssetType::BoneMask:
         return PKZL_ICON_CIRCLE_HALF;
      case AssetType::Ragdoll:
         return PKZL_ICON_PERSON_SIMPLE;
   }
   return PKZL_ICON_FILE;
}


// The folder of the tree for a path relative to the Assets folder, created if need be.
AssetBrowserPanel::Folder&
FindFolder(AssetBrowserPanel::Folder& root, const std::filesystem::path& path) {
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


// Sources go into the folders of their paths. The list is ordered by path, so folders are added
// in order.
AssetBrowserPanel::Folder
BuildFolderTree(const std::vector<AssetSource>& sources) {
   AssetBrowserPanel::Folder root;
   for (const AssetSource& source : sources) {
      FindFolder(root, source.path).sources.push_back(&source);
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
void
DragAsset(const AssetId id, const std::string& label) {
   if (ImGui::BeginDragDropSource()) {
      ImGui::SetDragDropPayload(AssetPayloadType, &id, sizeof(id));
      ImGui::TextUnformatted(label.c_str());
      ImGui::EndDragDropSource();
   }
}


// Whether an asset of this type can be dragged anywhere: a model into the scene, an
// environment, clip or animation graph onto the component that uses it, a clip or bone mask
// onto an animation graph's node, a skeleton onto a bone mask, a material onto a mesh's material
// slot, and a texture onto a material's.
bool
IsDraggable(const AssetType type) {
   return type == AssetType::Model || type == AssetType::Environment || type == AssetType::Clip || type == AssetType::AnimationGraph || type == AssetType::BoneMask || type == AssetType::Skeleton || type == AssetType::Material || type == AssetType::Texture || type == AssetType::Ragdoll;
}


// Whether a source compiles into a single asset that is edited in the editor (a graph, a bone
// mask, a material or a ragdoll), and so is drawn as a leaf, with nothing to open.
bool
IsEditedSource(const AssetSource& source) {
   return source.importer == AssetImporter::Graph || source.importer == AssetImporter::Mask || source.importer == AssetImporter::Material || source.importer == AssetImporter::Ragdoll;
}


// A file name made from a name that may hold characters file names cannot (a skeleton named
// after its root joint, "mixamorig:Hips").
std::string
MakeFileName(const std::string_view name) {
   std::string fileName(name);
   for (char& c : fileName) {
      if (std::string_view(R"(<>:"/\|?*)").contains(c) || static_cast<unsigned char>(c) < 32) {
         c = '_';
      }
   }
   return fileName;
}


// The asset that dragging a source drags: its main asset (its model, or its environment), if
// that can be dragged.
const AssetInfo*
FindDraggableAsset(const AssetSource& source) {
   if (!source.assets.empty() && IsDraggable(source.assets.front().type)) {
      return &source.assets.front();
   }
   return nullptr;
}


// The joint whose movement becomes root motion, chosen from the model's joints, indented to
// show the hierarchy. A joint named in the settings but not in the list (the model has not
// compiled, or no longer has it) is still shown, so that it is not lost by opening the combo.
void
DrawRootJointRow(std::string& joint, const std::span<const AssetBrowserPanel::JointChoice> joints) {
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
void
DrawRootMotionRows(RootMotionSettings& settings, const std::span<const AssetBrowserPanel::JointChoice> joints) {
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


// Rows for making a clip additive, in a PropertyTable. clips names the model's clips, to choose
// a reference clip from.
void
DrawAdditiveRows(AdditiveSettings& settings, const std::span<const std::string> clips) {
   static constexpr std::array<const char*, 2> references = {"Rest Pose", "Clip Frame"};
   int reference = static_cast<int>(settings.reference);
   if (Widgets::Combo("Reference", reference, references)) {
      settings.reference = static_cast<AdditiveReference>(reference);
   }
   ImGui::SetItemTooltip("The pose the clip's movement is measured from: the skeleton's rest pose, or a frame of a clip, such as the idle a lean was made on top of.");
   if (settings.reference != AdditiveReference::ClipFrame) {
      return;
   }

   Widgets::Row("Reference Clip");
   ImGui::SetNextItemWidth(-FLT_MIN);
   if (ImGui::BeginCombo("##ReferenceClip", settings.clip.empty() ? "(this clip)" : settings.clip.c_str(), ImGuiComboFlags_HeightLarge)) {
      if (ImGui::Selectable("(this clip)", settings.clip.empty())) {
         settings.clip.clear();
      }
      for (const std::string& clip : clips) {
         if (ImGui::Selectable(clip.c_str(), clip == settings.clip)) {
            settings.clip = clip;
         }
      }
      ImGui::EndCombo();
   }
   ImGui::SetItemTooltip("The clip whose frame the movement is measured from. It must be of the same skeleton.");
   Widgets::Float("Reference Time", settings.time, {.speed = 0.01f, .min = 0.0f, .max = 1000.0f, .format = "%.2f s"});
   ImGui::SetItemTooltip("Which frame of the reference clip, in seconds from its start.");
}


// One clip's settings: its own root motion, if it overrides the model's, and whether it is
// additive. Its events are edited in the clip viewer, where they can be placed while watching
// the clip.
void
DrawClipSettingsRows(ClipImportSettings& settings, const RootMotionSettings& modelRootMotion, const std::span<const AssetBrowserPanel::JointChoice> joints, const std::span<const std::string> clips) {
   if (const PropertyTable table("Clip"); table) {
      bool hasOwnRootMotion = settings.rootMotion.has_value();
      if (Widgets::Checkbox("Own Root Motion", hasOwnRootMotion)) {
         settings.rootMotion = hasOwnRootMotion ? std::optional(modelRootMotion) : std::nullopt;
      }
      ImGui::SetItemTooltip("Root motion settings of its own, rather than the model's.");
      if (settings.rootMotion) {
         DrawRootMotionRows(*settings.rootMotion, joints);
      }

      bool isAdditive = settings.additive.has_value();
      if (Widgets::Checkbox("Additive", isAdditive)) {
         settings.additive = isAdditive ? std::optional(AdditiveSettings{}) : std::nullopt;
      }
      ImGui::SetItemTooltip("Store the clip as its movement away from a reference pose, to be added to other poses by an animation graph's Additive node.");
      if (settings.additive) {
         DrawAdditiveRows(*settings.additive, clips);
      }
   }
   if (!settings.events.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::Text("%zu event%s, edited in the clip viewer", settings.events.size(), settings.events.size() == 1 ? "" : "s");
   }
}


// Gives the settings being edited the clips' events as saved. The clip viewer edits and saves
// events itself, so the copy here follows the saved ones: applying it then neither applies nor
// undoes changes made there.
void
SyncClipEvents(ModelImportSettings& edited, const ModelImportSettings& saved) {
   for (auto clip = edited.clips.begin(); clip != edited.clips.end();) {
      const auto savedClip = saved.clips.find(clip->first);
      clip->second.events = savedClip != saved.clips.end() ? savedClip->second.events : std::vector<ClipEvent>{};
      // A clip's settings are kept only while there is something in them.
      clip = clip->second == ClipImportSettings{} ? edited.clips.erase(clip) : std::next(clip);
   }
   for (const auto& [name, clip] : saved.clips) {
      if (!clip.events.empty()) {
         edited.clips[name].events = clip.events;
      }
   }
}
}


AssetBrowserPanel::AssetBrowserPanel(AssetDatabase& database, RefreshCallback onRefresh, CompileCallback onCompile, OpenGraphCallback onOpenGraph, OpenClipCallback onOpenClip, OpenMaterialCallback onOpenMaterial, OpenRagdollCallback onOpenRagdoll)
: Panel("Assets", PKZL_ICON_FOLDERS)
, m_Database(database)
, m_OnRefresh(std::move(onRefresh))
, m_OnCompile(std::move(onCompile))
, m_OnOpenGraph(std::move(onOpenGraph))
, m_OnOpenClip(std::move(onOpenClip))
, m_OnOpenMaterial(std::move(onOpenMaterial))
, m_OnOpenRagdoll(std::move(onOpenRagdoll)) {}


void
AssetBrowserPanel::InvalidateAssets(std::span<const AssetId>) {
   // The skeletons may have changed. Read again when next drawn.
   m_JointsSource = {};
   m_MaskJointsSkeleton = {};
}


// Saving changes a source's file, which the tree is drawn from, so buttons and menus only note
// what was asked for, and it is done once the panel has been drawn. Compiles are only asked
// for: the editor starts them between frames.
void
AssetBrowserPanel::OnImGui(EditorContext&) {
   if (ImGui::Button(PKZL_ICON_ARROWS_CLOCKWISE " Refresh")) {
      m_IsRefreshRequested = true;
   }
   ImGui::SetItemTooltip("Look for new, changed and removed files in the Assets folder, and compile what changed. The editor also does this whenever its window regains focus.");
   ImGui::SameLine();
   if (ImGui::Button(PKZL_ICON_ARROWS_COUNTER_CLOCKWISE " Reimport All")) {
      std::vector<AssetId> sources;
      for (const AssetSource& source : m_Database.GetSources()) {
         sources.push_back(source.id);
      }
      m_OnCompile(sources);
   }
   ImGui::SetItemTooltip("Compile every source again, whether it changed or not.");
   ImGui::SameLine();
   if (ImGui::Button(PKZL_ICON_PLUS " New Material")) {
      const AssetSource* selected = m_SelectedSource.IsNull() ? nullptr : m_Database.FindSource(m_SelectedSource);
      CreateMaterial(selected != nullptr ? selected->path.parent_path() : std::filesystem::path(), "New Material", CreateNewMaterial());
   }
   ImGui::SetItemTooltip("Start a material in the folder of the selected file, or in the Assets folder if nothing is selected. Folders also have New Material on their context menus.");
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
   if (m_Database.IsCompiling()) {
      const CompileProgress progress = m_Database.GetCompileProgress();
      ImGui::SameLine();
      const float fraction = progress.sourceCount > 0 ? static_cast<float>(progress.importedCount) / static_cast<float>(progress.sourceCount) : 1.0f;
      const std::string text = std::format("Compiling {}/{}", progress.importedCount, progress.sourceCount);
      ImGui::ProgressBar(fraction, ImVec2(ImGui::CalcTextSize("Compiling 0000/0000").x + ImGui::GetStyle().FramePadding.x * 2.0f, 0.0f), text.c_str());
      ImGui::SetItemTooltip("Sources are being compiled in the background. Those being compiled cannot be changed until it is done; the assets they produce replace the ones in use once every source is done.");
   }

   const ImGuiTableFlags tableFlags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
   if (ImGui::BeginTable("AssetBrowser", 2, tableFlags, ImGui::GetContentRegionAvail())) {
      ImGui::TableSetupColumn("Tree", ImGuiTableColumnFlags_WidthStretch, 0.6f);
      ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 0.4f);
      ImGui::TableNextRow();

      ImGui::TableNextColumn();
      if (ImGui::BeginChild("Tree")) {
         if (m_Database.GetSources().empty()) {
            const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
            ImGui::TextWrapped("No assets. Put glTF models (.gltf, .glb), FBX models (.fbx) and HDR panoramas (.hdr) in the project's Assets folder, or make an animation graph in the graph panel.");
         }
         DrawFolder(BuildFolderTree(m_Database.GetSources()), {});
         if (ImGui::BeginPopupContextWindow("TreeMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
            if (ImGui::MenuItem(PKZL_ICON_PLUS " New Material")) {
               CreateMaterial({}, "New Material", CreateNewMaterial());
            }
            ImGui::SetItemTooltip("Start a material in the Assets folder.");
            ImGui::EndPopup();
         }
      }
      ImGui::EndChild();

      ImGui::TableNextColumn();
      if (ImGui::BeginChild("Details")) {
         DrawDetails();
      }
      ImGui::EndChild();

      ImGui::EndTable();
   }

   if (std::exchange(m_IsMaskSaveRequested, false)) {
      if (const AssetSource* source = m_Database.FindSource(m_EditedMaskSource); source != nullptr && !IsBeingCompiled(*source)) {
         try {
            SaveBoneMaskSource(m_Database.GetAssetsDirectory() / source->path, m_EditedMask);
            m_SavedMask = m_EditedMask;
            m_ReimportRequest = source->id;
         } catch (const std::exception& e) {
            PKZL_LOG_ERROR("{}", e.what());
         }
      }
   }
   if (std::exchange(m_IsRefreshRequested, false)) {
      m_OnRefresh();
   }
   // The refresh that finds a new source may wait for a compile under way, so it is looked for
   // until it is found.
   if (m_CreatedSource) {
      const auto source = std::ranges::find(m_Database.GetSources(), *m_CreatedSource, &AssetSource::path);
      if (source != m_Database.GetSources().end()) {
         m_CreatedSource.reset();
         m_SelectedSource = source->id;
         if (source->importer == AssetImporter::Material) {
            m_OnOpenMaterial(source->id);
         } else if (source->importer == AssetImporter::Ragdoll) {
            m_OnOpenRagdoll(source->id);
         }
      }
   }
   if (std::exchange(m_IsApplyRequested, false)) {
      try {
         m_Database.SetImportSettings(m_EditedSettingsSource, m_EditedSettings);
         m_ReimportRequest = m_EditedSettingsSource;
      } catch (const std::exception& e) {
         PKZL_LOG_ERROR("{}", e.what());
      }
   }
   if (const std::optional<AssetId> source = std::exchange(m_ReimportRequest, std::nullopt)) {
      m_OnCompile({&*source, 1});
   }
}


// Its files are being read, and its compiled files written, on other threads, so it is not
// changed until the compile is done (see "Compiling in the background" in AssetDatabase.h).
bool
AssetBrowserPanel::IsBeingCompiled(const AssetSource& source) const {
   return m_Database.IsCompiling(source.id);
}


void
AssetBrowserPanel::DrawFolder(const Folder& folder, const std::filesystem::path& folderPath) {
   const ImGuiTreeNodeFlags folderFlags = s_RowFlags | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_DefaultOpen;
   for (const Folder& subfolder : folder.folders) {
      const std::filesystem::path subfolderPath = folderPath / Filesystem::FromUtf8(subfolder.name);
      bool isOpen = false;
      {
         const ScopedTreeRowStyle rowStyle;
         isOpen = ImGui::TreeNodeEx(subfolder.name.c_str(), folderFlags, "%s %s", PKZL_ICON_FOLDER_SIMPLE, subfolder.name.c_str());
      }
      if (ImGui::BeginPopupContextItem("FolderMenu")) {
         if (ImGui::MenuItem(PKZL_ICON_PLUS " New Material")) {
            CreateMaterial(subfolderPath, "New Material", CreateNewMaterial());
         }
         ImGui::SetItemTooltip("Start a material in this folder.");
         ImGui::EndPopup();
      }
      if (isOpen) {
         DrawFolder(subfolder, subfolderPath);
         ImGui::TreePop();
      }
   }
   for (const AssetSource* source : folder.sources) {
      DrawSource(*source);
   }
}


// A graph source is drawn as a leaf: its one asset is the graph itself, so there is nothing to
// open, and a double-click opens the graph in the graph panel instead.
void
AssetBrowserPanel::DrawSource(const AssetSource& source) {
   const ScopedId id(&source);
   const bool isGraph = source.importer == AssetImporter::Graph;
   ImGuiTreeNodeFlags flags = s_RowFlags | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
   if (source.assets.empty() || IsEditedSource(source)) {
      flags |= ImGuiTreeNodeFlags_Leaf;
   }
   if (source.id == m_SelectedSource) {
      flags |= ImGuiTreeNodeFlags_Selected;
   }
   const std::string label = Filesystem::ToUtf8(source.path.filename());
   bool isOpen = false;
   {
      const ScopedTreeRowStyle rowStyle;
      isOpen = ImGui::TreeNodeEx("##Source", flags, "%s %s", GetImporterIcon(source.importer), label.c_str());
   }
   if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
      m_SelectedSource = source.id;
   }
   if (isGraph) {
      if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
         m_OnOpenGraph(m_Database.GetAssetsDirectory() / source.path);
      }
      ImGui::SetItemTooltip("Double-click to open the graph; drag it onto an Animator to play it.");
   } else if (source.importer == AssetImporter::Mask) {
      ImGui::SetItemTooltip("Select to edit the mask's weights; drag it onto the Mask of a Layered Blend or Additive node.");
   } else if (source.importer == AssetImporter::Material) {
      if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
         m_OnOpenMaterial(source.id);
      }
      ImGui::SetItemTooltip("Double-click to edit the material; drag it onto a material slot of a Mesh Instance.");
   } else if (source.importer == AssetImporter::Ragdoll) {
      if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
         m_OnOpenRagdoll(source.id);
      }
      ImGui::SetItemTooltip("Double-click to edit the ragdoll; drag it onto a Ragdoll component's Asset.");
   }
   if (const AssetInfo* asset = FindDraggableAsset(source)) {
      DragAsset(asset->id, label);
   }
   if (ImGui::BeginPopupContextItem("SourceMenu")) {
      if (ImGui::MenuItem(PKZL_ICON_ARROWS_COUNTER_CLOCKWISE " Reimport")) {
         m_ReimportRequest = source.id;
      }
      ImGui::EndPopup();
   }

   // A source that is not compiled says so after its name. A failed one may still have the
   // assets of its last successful compile, which stay usable.
   if (IsBeingCompiled(source)) {
      const ScopedTreeRowStyle rowStyle;
      ImGui::SameLine();
      ImGui::TextDisabled("(compiling)");
   } else if (source.state != AssetSourceState::Compiled) {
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
   if (IsEditedSource(source)) {
      ImGui::TreePop();
      return;
   }
   for (const AssetInfo& asset : source.assets) {
      const ScopedId assetId(&asset);
      {
         const ScopedTreeRowStyle rowStyle;
         ImGui::TreeNodeEx("##Asset", s_RowFlags | ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s %s", GetAssetTypeIcon(asset.type), asset.name.c_str());
      }
      if (IsDraggable(asset.type)) {
         DragAsset(asset.id, asset.name);
      }
      if (asset.type == AssetType::Clip) {
         if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            m_OnOpenClip(asset.id);
         }
         ImGui::SetItemTooltip("%s %s\nDouble-click to view it, and edit its events.", GetAssetTypeName(asset.type).data(), std::format("{}", asset.id).c_str());
      } else {
         ImGui::SetItemTooltip("%s %s", GetAssetTypeName(asset.type).data(), std::format("{}", asset.id).c_str());
      }
      if (asset.type == AssetType::Skeleton && ImGui::BeginPopupContextItem("SkeletonMenu")) {
         if (ImGui::MenuItem(PKZL_ICON_CIRCLE_HALF " New Bone Mask")) {
            CreateMask(source, asset);
         }
         ImGui::SetItemTooltip("Start a bone mask for this skeleton, in a new file beside the model.");
         if (ImGui::MenuItem(PKZL_ICON_PERSON_SIMPLE " New Ragdoll")) {
            CreateRagdoll(source, asset);
         }
         ImGui::SetItemTooltip("Start a ragdoll for this skeleton, fitted to the meshes skinned to it, in a new file beside the model, and open it in the ragdoll editor.");
         ImGui::EndPopup();
      }
      if (asset.type == AssetType::Material && ImGui::BeginPopupContextItem("MaterialMenu")) {
         if (ImGui::MenuItem(PKZL_ICON_PALETTE " New Material From This")) {
            try {
               MaterialAsset material = ReadAssetFile<MaterialAsset>(m_Database.GetCompiledDirectory(), asset.id);
               material.name.clear();
               CreateMaterial(source.path.parent_path(), asset.name, material);
            } catch (const std::exception& e) {
               PKZL_LOG_ERROR("Cannot copy the material '{}': {}", asset.name, e.what());
            }
         }
         ImGui::SetItemTooltip("Copy this material into a material file beside the model, which can be edited, and given to the model's meshes in their material slots.");
         ImGui::EndPopup();
      }
      const ScopedTreeRowStyle rowStyle;
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted(GetAssetTypeName(asset.type).data());
   }
   ImGui::TreePop();
}


void
AssetBrowserPanel::LoadJoints(const AssetSource& source) {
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
void
AssetBrowserPanel::DrawClipSettings(const AssetSource& source) {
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
      std::vector<std::string> clipNames;
      for (const AssetInfo& asset : source.assets | std::views::filter(isClip)) {
         clipNames.push_back(asset.name);
      }
      for (const AssetInfo& asset : source.assets | std::views::filter(isClip)) {
         // A clip's settings are kept only while there is something in them, so that the
         // .meta lists only the clips that have been set up.
         const auto existing = m_EditedSettings.clips.find(asset.name);
         ClipImportSettings settings = existing != m_EditedSettings.clips.end() ? existing->second : ClipImportSettings{};
         const bool isSet = settings != ClipImportSettings{};
         // A clip with settings of its own is marked; the ### keeps its id the same either way.
         const std::string label = std::format("{}{}###{}", asset.name, isSet ? " *" : "", asset.name);
         if (ImGui::TreeNode(label.c_str())) {
            DrawClipSettingsRows(settings, m_EditedSettings.rootMotion, m_Joints, clipNames);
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


void
AssetBrowserPanel::DrawDetails() {
   const AssetSource* source = m_SelectedSource.IsNull() ? nullptr : m_Database.FindSource(m_SelectedSource);
   if (source == nullptr) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("Select a source file to see its import settings. Drag a model into the viewport or the hierarchy to add it to the scene, or a panorama onto a SkyLight's Panorama to light it.");
      return;
   }

   // The settings shown are a copy, edited freely and written to the source only when
   // applied. A different source being selected starts the copy afresh.
   if (m_EditedSettingsSource != source->id) {
      m_EditedSettingsSource = source->id;
      m_EditedSettings = source->settings;
   }
   SyncClipEvents(m_EditedSettings, source->settings);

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
   // What is shown above is from before the compile, which replaces it once it is done.
   const bool isBeingCompiled = IsBeingCompiled(*source);
   if (isBeingCompiled) {
      ImGui::TextDisabled("Compiling...");
   }
   ImGui::Spacing();

   if (source->importer == AssetImporter::Mask) {
      DrawMaskDetails(*source);
      return;
   }
   if (source->importer == AssetImporter::Material) {
      if (ImGui::Button(PKZL_ICON_PALETTE " Edit Material")) {
         m_OnOpenMaterial(source->id);
      }
      ImGui::SetItemTooltip("Open the material in the material editor. Double-clicking it does too.");
      return;
   }
   if (source->importer == AssetImporter::Ragdoll) {
      if (ImGui::Button(PKZL_ICON_PERSON_SIMPLE " Edit Ragdoll")) {
         m_OnOpenRagdoll(source->id);
      }
      ImGui::SetItemTooltip("Open the ragdoll in the ragdoll editor. Double-clicking it does too.");
      return;
   }
   if (!IsModelImporter(source->importer)) {
      ImGui::TextDisabled("No import settings");
      if (ImGui::Button(PKZL_ICON_ARROWS_COUNTER_CLOCKWISE " Reimport")) {
         m_ReimportRequest = source->id;
      }
      ImGui::SetItemTooltip("Import the source again.%s", isBeingCompiled ? " It is being compiled now, so it is compiled again once that is done." : "");
      return;
   }

   if (const PropertyTable table("ImportSettings"); table) {
      Widgets::Float("Scale", m_EditedSettings.scale, {.speed = 0.002f, .min = 0.0001f, .max = 10000.0f, .isLogarithmic = true});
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
      {
         const ScopedDisabled disabled(isBeingCompiled);
         if (ImGui::Button(PKZL_ICON_CHECK " Apply & Reimport")) {
            m_IsApplyRequested = true;
         }
      }
      ImGui::SetItemTooltip(isBeingCompiled ? "The source is being compiled. Its settings can be applied once that is done." : "Save these settings to the source's .meta file, and reimport it with them.");
      ImGui::SameLine();
      if (ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert")) {
         m_EditedSettings = source->settings;
      }
      ImGui::SetItemTooltip("Go back to the saved settings.");
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextUnformatted("Not applied");
   } else {
      if (ImGui::Button(PKZL_ICON_ARROWS_COUNTER_CLOCKWISE " Reimport")) {
         m_ReimportRequest = source->id;
      }
      ImGui::SetItemTooltip("Import the source again with its saved settings.");
   }
}


void
AssetBrowserPanel::CreateMask(const AssetSource& source, const AssetInfo& skeleton) {
   const std::filesystem::path folder = source.path.parent_path();
   const std::string name = MakeFileName(std::format("{} Mask", skeleton.name));
   std::filesystem::path path = folder / Filesystem::FromUtf8(name + std::string(BoneMaskFileExtension));
   for (int number = 2; std::filesystem::exists(m_Database.GetAssetsDirectory() / path); ++number) {
      path = folder / Filesystem::FromUtf8(std::format("{} {}{}", name, number, BoneMaskFileExtension));
   }
   try {
      SaveBoneMaskSource(m_Database.GetAssetsDirectory() / path, {.skeleton = skeleton.id});
      m_CreatedSource = path;
      m_IsRefreshRequested = true;
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{}", e.what());
   }
}


// The fit is only a starting point, so a skeleton that cannot be fitted (one with no hips) still
// gets its file, with no bones, for bones to be added by hand.
void
AssetBrowserPanel::CreateRagdoll(const AssetSource& source, const AssetInfo& skeleton) {
   RagdollSource ragdoll{.skeleton = skeleton.id};
   try {
      std::vector<AssetId> meshes;
      for (const SkinnedMesh& mesh : FindSkinnedMeshes(m_Database, skeleton.id)) {
         meshes.push_back(mesh.id);
      }
      ragdoll.ragdoll = FitRagdollToMeshes(m_Database, skeleton.id, meshes);
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("Cannot fit a ragdoll to the skeleton '{}', so it starts with no bones: {}", skeleton.name, e.what());
   }
   const std::filesystem::path folder = source.path.parent_path();
   const std::string name = MakeFileName(std::format("{} Ragdoll", skeleton.name));
   std::filesystem::path path = folder / Filesystem::FromUtf8(name + std::string(RagdollFileExtension));
   for (int number = 2; std::filesystem::exists(m_Database.GetAssetsDirectory() / path); ++number) {
      path = folder / Filesystem::FromUtf8(std::format("{} {}{}", name, number, RagdollFileExtension));
   }
   try {
      SaveRagdollSource(m_Database.GetAssetsDirectory() / path, ragdoll);
      m_CreatedSource = path;
      m_IsRefreshRequested = true;
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{}", e.what());
   }
}


void
AssetBrowserPanel::LoadMaskJoints(const AssetId skeleton) {
   if (m_MaskJointsSkeleton == skeleton) {
      return;
   }
   m_MaskJointsSkeleton = skeleton;
   m_MaskJoints.clear();
   if (skeleton.IsNull()) {
      return;
   }
   try {
      const SkeletonAsset skeletonAsset = ReadAssetFile<SkeletonAsset>(m_Database.GetCompiledDirectory(), skeleton);
      const Skeleton& joints = skeletonAsset.skeleton;
      for (uint32_t joint = 0; joint < joints.GetJointCount(); ++joint) {
         const uint16_t parent = joints.GetParents()[joint];
         // Parents come before their children, so a parent's depth is already known.
         const bool isRoot = parent == NoParent;
         m_MaskJoints.push_back({.name = joints.GetJointNames()[joint], .depth = isRoot ? 0 : m_MaskJoints[parent].depth + 1, .parent = isRoot ? -1 : static_cast<int32_t>(parent)});
      }
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("Cannot list the joints of skeleton {}: {}", skeleton, e.what());
   }
}


// The mask being edited is a copy, saved to its file only when applied, as a model's import
// settings are. Selecting a different mask starts the copy afresh from its file. Changes made
// to the file elsewhere while it is selected are not picked up until it is selected again.
void
AssetBrowserPanel::DrawMaskDetails(const AssetSource& source) {
   if (m_EditedMaskSource != source.id) {
      m_EditedMaskSource = source.id;
      m_MaskError.clear();
      try {
         m_SavedMask = LoadBoneMaskSource(m_Database.GetAssetsDirectory() / source.path);
      } catch (const std::exception& e) {
         m_SavedMask = {};
         m_MaskError = e.what();
      }
      m_EditedMask = m_SavedMask;
   }
   if (!m_MaskError.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::Error);
      ImGui::TextWrapped("%s", m_MaskError.c_str());
      return;
   }

   if (const PropertyTable table("Mask"); table) {
      const AssetInfo* skeleton = m_EditedMask.skeleton.IsNull() ? nullptr : m_Database.FindAsset(m_EditedMask.skeleton);
      Widgets::Text("Skeleton", m_EditedMask.skeleton.IsNull() ? "None" : skeleton != nullptr ? skeleton->name
                                                                                              : std::format("Missing {}", m_EditedMask.skeleton));
      if (ImGui::BeginDragDropTarget()) {
         if (const std::optional<AssetId> dropped = AcceptAssetDrop(m_Database, AssetType::Skeleton)) {
            m_EditedMask.skeleton = *dropped;
         }
         ImGui::EndDragDropTarget();
      }
      ImGui::SetItemTooltip("The skeleton whose joints are listed to give weights to. Drag another skeleton here to change it. The mask names its joints, so it works on any skeleton with joints of the same names.");
   }

   DrawMaskWeights();

   ImGui::Spacing();
   if (m_EditedMask != m_SavedMask) {
      const bool isBeingCompiled = IsBeingCompiled(source);
      {
         const ScopedDisabled disabled(isBeingCompiled);
         if (ImGui::Button(PKZL_ICON_CHECK " Apply")) {
            m_IsMaskSaveRequested = true;
         }
      }
      ImGui::SetItemTooltip(isBeingCompiled ? "The mask is being compiled. It can be saved once that is done." : "Save the mask to its file, and compile it.");
      ImGui::SameLine();
      if (ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert")) {
         m_EditedMask = m_SavedMask;
      }
      ImGui::SetItemTooltip("Go back to the saved mask.");
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextUnformatted("Not applied");
   }
}


// The skeleton's joints as a tree, each with its weight. A joint with no weight is left out of
// the mask altogether, so the file lists only the joints the mask covers. Most masks cover whole
// branches (an arm, the upper body), so each joint's menu sets its whole branch at once.
void
AssetBrowserPanel::DrawMaskWeights() {
   LoadMaskJoints(m_EditedMask.skeleton);
   std::map<std::string, float, std::less<>>& weights = m_EditedMask.mask.weights;
   if (m_MaskJoints.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("Choose a skeleton, by dragging one here from a model, to give its joints weights.");
      return;
   }

   const auto setWeight = [&](const std::string& joint, const float weight) {
      if (weight > 0.0f) {
         weights[joint] = std::min(weight, 1.0f);
      } else {
         weights.erase(joint);
      }
   };
   // Sets a joint's weight, and every joint's below it. Parents come before their children, so
   // one pass from the joint finds every joint whose parent is in the branch.
   const auto setBranch = [&](const std::size_t root, const float weight) {
      std::vector<bool> isInBranch(m_MaskJoints.size(), false);
      for (std::size_t joint = root; joint < m_MaskJoints.size(); ++joint) {
         const int32_t parent = m_MaskJoints[joint].parent;
         isInBranch[joint] = joint == root || (parent >= 0 && isInBranch[static_cast<std::size_t>(parent)]);
         if (isInBranch[joint]) {
            setWeight(m_MaskJoints[joint].name, weight);
         }
      }
   };

   if (ImGui::Button("Clear")) {
      weights.clear();
   }
   ImGui::SetItemTooltip("Give every joint a weight of 0.");
   ImGui::SameLine();
   if (ImGui::Button("All")) {
      setBranch(0, 1.0f);
      for (std::size_t joint = 1; joint < m_MaskJoints.size(); ++joint) {
         if (m_MaskJoints[joint].parent < 0) {
            setBranch(joint, 1.0f);
         }
      }
   }
   ImGui::SetItemTooltip("Give every joint a weight of 1.");
   ImGui::SameLine();
   ImGui::TextDisabled("Right-click a joint to set its whole branch.");

   if (ImGui::BeginTable("MaskWeights", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) {
      ImGui::TableSetupColumn("Joint", ImGuiTableColumnFlags_WidthStretch, 0.6f);
      ImGui::TableSetupColumn("Weight", ImGuiTableColumnFlags_WidthStretch, 0.4f);
      for (std::size_t joint = 0; joint < m_MaskJoints.size(); ++joint) {
         const MaskJoint& maskJoint = m_MaskJoints[joint];
         const ScopedId id(static_cast<int>(joint));
         const auto found = weights.find(maskJoint.name);
         float weight = found != weights.end() ? found->second : 0.0f;

         ImGui::TableNextRow();
         ImGui::TableNextColumn();
         ImGui::AlignTextToFramePadding();
         {
            const ScopedColor color(ImGuiCol_Text, weight > 0.0f ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : Theme::TextMuted);
            ImGui::Text("%*s%s", static_cast<int>(maskJoint.depth * 2), "", maskJoint.name.c_str());
         }
         if (ImGui::BeginPopupContextItem("JointMenu")) {
            if (ImGui::MenuItem("Set Branch to 1")) {
               setBranch(joint, 1.0f);
            }
            if (ImGui::MenuItem("Set Branch to 0")) {
               setBranch(joint, 0.0f);
            }
            if (ImGui::MenuItem("Set Branch to This Weight", nullptr, false, weight > 0.0f)) {
               setBranch(joint, weight);
            }
            ImGui::EndPopup();
         }

         ImGui::TableNextColumn();
         ImGui::SetNextItemWidth(-FLT_MIN);
         if (Widgets::FloatValue("##Weight", weight, {.speed = 0.005f, .min = 0.0f, .max = 1.0f, .format = "%.2f"})) {
            setWeight(maskJoint.name, weight);
         }
      }
      ImGui::EndTable();
   }

   // Joints the mask names that the skeleton does not have are kept, as they may be meant for
   // another skeleton of the rig, but said.
   const std::size_t unknownCount = std::ranges::count_if(weights, [&](const auto& weight) {
      return !std::ranges::contains(m_MaskJoints, weight.first, &MaskJoint::name);
   });
   if (unknownCount > 0) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("%zu weighted joint%s not in this skeleton, kept as they are.", unknownCount, unknownCount == 1 ? " is" : "s are");
   }
}


void
AssetBrowserPanel::CreateMaterial(const std::filesystem::path& folder, const std::string_view name, const MaterialAsset& material) {
   const std::string fileName = MakeFileName(name);
   std::filesystem::path path = folder / Filesystem::FromUtf8(fileName + std::string(MaterialFileExtension));
   for (int number = 2; std::filesystem::exists(m_Database.GetAssetsDirectory() / path); ++number) {
      path = folder / Filesystem::FromUtf8(std::format("{} {}{}", fileName, number, MaterialFileExtension));
   }
   try {
      SaveMaterialSource(m_Database.GetAssetsDirectory() / path, material);
      m_CreatedSource = path;
      m_IsRefreshRequested = true;
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{}", e.what());
   }
}

}
