#include "PikzelEd/Panels/AssetBrowserPanel.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Platform/Process.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelAssetPipeline/BoneMaskFile.h"
#include "PikzelAssetPipeline/MaterialFile.h"
#include "PikzelAssetPipeline/RagdollFile.h"
#include "PikzelEd/Panels/AssetViewerPanel.h"
#include "PikzelEd/RagdollMeshes.h"
#include "PikzelEd/Toasts.h"
#include "PikzelEd/Trash.h"
#include "PikzelImGui/AssetDragDrop.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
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

// A folder of the folder pane: its subfolders, and the model files directly in it, which the
// pane shows as folders too. Rebuilt every frame from the folders read from disk and the
// database's sources, which is cheap for the few hundred files of a typical project, and means
// the panel never holds on to a view of the database that a refresh could make out of date.
struct AssetBrowserPanel::FolderNode {
   std::string name;
   // Relative to the Assets folder; empty for the Assets folder itself.
   std::filesystem::path path;
   // A std::vector, rather than a map by name, because it may hold the incomplete type FolderNode.
   std::vector<FolderNode> folders;
   std::vector<const AssetSource*> models;
};

namespace {

enum class ItemKind : uint8_t {
   Folder,
   // A model file (glTF or FBX), which is shown as a folder of the assets compiled from it.
   Model,
   // Any other source file: an image, panorama, graph, bone mask, material, ragdoll or scene.
   Source,
   // An asset compiled from a model file.
   Asset,
};

}

struct AssetBrowserPanel::Item {
   ItemKind kind = ItemKind::Folder;
   // What the tile is labelled with: a folder's name, a file's name without its extension, or an
   // asset's name.
   std::string name;
   // Relative to the Assets folder. Empty for an asset.
   std::filesystem::path path;
   // A model or source file's source; for an asset, the source it was compiled from.
   const AssetSource* source = nullptr;
   // An asset item's asset; for a model or source file, its main asset, if it has compiled, which
   // its thumbnail shows and dragging it drags.
   const AssetInfo* asset = nullptr;
};

namespace {

// How often the Assets folder is read for folders, which the database does not list. Reading it every frame would cost a walk of the folder sixty times a second; this
// catches a folder made in the file manager quickly enough, and the panel reads it at once after
// changing anything itself.
constexpr std::chrono::milliseconds s_ScanInterval(1000);

// The flags every row of the folder pane shares: the same look as the hierarchy's tree.
constexpr ImGuiTreeNodeFlags s_RowFlags = ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_DrawLinesToNodes | ImGuiTreeNodeFlags_FramePadding;

// Characters a file name cannot hold on Windows, which is the strictest of the platforms.
constexpr std::string_view s_InvalidFileNameCharacters = R"(<>:"/\|?*)";


// Makes the rows of the folder pane touch, as in the hierarchy (see HierarchyPanel::DrawEntity):
// the vertical item spacing becomes padding inside each row, which keeps the same row pitch but
// leaves no gaps between rows that would look like breaks in a highlight.
class ScopedTreeRowStyle {
public:
   ScopedTreeRowStyle()
   : m_Padding(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, ImGui::GetStyle().ItemSpacing.y * 0.5f))
   , m_Spacing(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f)) {}

private:
   ScopedStyle m_Padding;
   ScopedStyle m_Spacing;
};


const DuotoneIcon&
GetAssetTypeIcon(const AssetType type) {
   switch (type) {
      case AssetType::Texture:
         return DuotoneIcons::Image;
      case AssetType::Material:
         return DuotoneIcons::Palette;
      case AssetType::Mesh:
         return DuotoneIcons::Polygon;
      case AssetType::Model:
         return DuotoneIcons::Cube;
      case AssetType::Environment:
         return DuotoneIcons::SunHorizon;
      case AssetType::Skeleton:
         return DuotoneIcons::Bone;
      case AssetType::Clip:
         return DuotoneIcons::FilmStrip;
      case AssetType::AnimationGraph:
         return DuotoneIcons::Graph;
      case AssetType::BoneMask:
         return DuotoneIcons::CircleHalf;
      case AssetType::Ragdoll:
         return DuotoneIcons::PersonSimple;
      case AssetType::Scene:
         return DuotoneIcons::FilmSlate;
      case AssetType::Prefab:
         return DuotoneIcons::Package;
      case AssetType::AudioClip:
         return DuotoneIcons::Waveform;
      case AssetType::Font:
         return DuotoneIcons::TextAa;
      case AssetType::CollisionMesh:
         return DuotoneIcons::Polygon;
   }
   return DuotoneIcons::File;
}


const DuotoneIcon&
GetImporterIcon(const AssetImporter importer) {
   switch (importer) {
      case AssetImporter::Gltf:
      case AssetImporter::Fbx:
         return DuotoneIcons::Cube;
      case AssetImporter::Hdr:
         return DuotoneIcons::SunHorizon;
      case AssetImporter::Graph:
         return DuotoneIcons::Graph;
      case AssetImporter::Mask:
         return DuotoneIcons::CircleHalf;
      case AssetImporter::Material:
         return DuotoneIcons::Palette;
      case AssetImporter::Ragdoll:
         return DuotoneIcons::PersonSimple;
      case AssetImporter::Texture:
         return DuotoneIcons::Image;
      case AssetImporter::Scene:
         return DuotoneIcons::FilmSlate;
      case AssetImporter::Prefab:
         return DuotoneIcons::Package;
      case AssetImporter::Audio:
         return DuotoneIcons::Waveform;
      case AssetImporter::Font:
         return DuotoneIcons::TextAa;
   }
   return DuotoneIcons::File;
}


const DuotoneIcon&
GetItemIcon(const AssetBrowserPanel::Item& item) {
   switch (item.kind) {
      case ItemKind::Folder:
         return DuotoneIcons::FolderSimple;
      case ItemKind::Model:
      case ItemKind::Source:
         return GetImporterIcon(item.source->importer);
      case ItemKind::Asset:
         return GetAssetTypeIcon(item.asset->type);
   }
   return DuotoneIcons::File;
}


// What a tile says it is, under its name.
std::string
GetItemTypeName(const AssetBrowserPanel::Item& item) {
   switch (item.kind) {
      case ItemKind::Folder:
         return "Folder";
      case ItemKind::Asset:
         return std::string(GetAssetTypeName(item.asset->type));
      case ItemKind::Model:
      case ItemKind::Source:
         switch (item.source->importer) {
            case AssetImporter::Gltf:
               return "glTF Model";
            case AssetImporter::Fbx:
               return "FBX Model";
            case AssetImporter::Hdr:
               return "Panorama";
            case AssetImporter::Graph:
               return "Animation Graph";
            case AssetImporter::Mask:
               return "Bone Mask";
            case AssetImporter::Material:
               return "Material";
            case AssetImporter::Ragdoll:
               return "Ragdoll";
            case AssetImporter::Texture:
               return "Texture";
            case AssetImporter::Scene:
               return "Scene";
            case AssetImporter::Prefab:
               return "Prefab";
            case AssetImporter::Audio:
               return "Audio Clip";
            case AssetImporter::Font:
               return "Font";
         }
   }
   return "File";
}


// Whether an asset of this type can be dragged anywhere: a model or prefab into the scene, an
// environment, clip, animation graph or audio clip onto the component that uses it, a clip or bone mask
// onto an animation graph's node, a skeleton onto a bone mask, a material onto a mesh's material
// slot, and a texture onto a material's.
bool
IsDraggable(const AssetType type) {
   return type == AssetType::Model || type == AssetType::Environment || type == AssetType::Clip || type == AssetType::AnimationGraph || type == AssetType::BoneMask || type == AssetType::Skeleton || type == AssetType::Material || type == AssetType::Texture || type == AssetType::Ragdoll || type == AssetType::Prefab || type == AssetType::AudioClip;
}


// Whether the item is a file or folder of its own, which can be renamed and deleted. An asset
// compiled from a model is part of the model, and changes only with it.
bool
IsFileItem(const AssetBrowserPanel::Item& item) {
   return item.kind != ItemKind::Asset;
}


// What double-clicking the item does, for its tooltip, or nothing if it does nothing.
std::optional<std::string_view>
GetOpenHint(const AssetBrowserPanel::Item& item) {
   switch (item.kind) {
      case ItemKind::Folder:
      case ItemKind::Model:
         return "Double-click to open it.";
      case ItemKind::Source:
         switch (item.source->importer) {
            case AssetImporter::Graph:
               return "Double-click to edit it in the graph panel; drag it onto an Animator to play it.";
            case AssetImporter::Mask:
               return "Double-click to edit it in the bone mask editor; drag it onto the Mask of a Layered Blend or Additive node.";
            case AssetImporter::Material:
               return "Double-click to edit it in the material editor; drag it onto a material slot of a Mesh Instance.";
            case AssetImporter::Ragdoll:
               return "Double-click to edit it in the ragdoll editor; drag it onto a Ragdoll component's Asset.";
            case AssetImporter::Hdr:
               return "Double-click to look at it in the asset viewer; drag it onto a SkyLight's Panorama to light the scene with it.";
            case AssetImporter::Texture:
               return "Double-click to look at it in the asset viewer; drag it onto a material's texture slot of the same color space.";
            case AssetImporter::Scene:
               return "Double-click to open the scene, in place of the one being edited.";
            case AssetImporter::Prefab:
               return "Double-click to edit the prefab in the prefab editor, beside the scene; drag it into the viewport or the hierarchy to add an instance of it.";
            case AssetImporter::Audio:
               return "Drag it onto an Audio Emitter's Clip to play it.";
            default:
               return std::nullopt;
         }
      case ItemKind::Asset:
         switch (item.asset->type) {
            case AssetType::Clip:
               return "Double-click to view it, and edit its events, in the clip viewer.";
            case AssetType::Model:
               return "Double-click to look at it in the asset viewer; drag it into the viewport or the hierarchy to add it to the scene.";
            case AssetType::Mesh:
            case AssetType::Skeleton:
            case AssetType::Texture:
            case AssetType::Environment:
               return "Double-click to look at it in the asset viewer.";
            case AssetType::Material:
               return "Double-click to look at it in the material editor, read only: a model's materials are compiled from the model. To edit a copy, use New Material From This on its menu.";
            case AssetType::CollisionMesh:
               return "Drag it onto a Collider's Collision Mesh, to collide as its convex hull or its triangles.";
            default:
               return std::nullopt;
         }
   }
   return std::nullopt;
}


// The asset that dragging a source drags: its main asset (its model, or its environment), if
// that can be dragged.
const AssetInfo*
FindMainAsset(const AssetSource& source) {
   return source.assets.empty() ? nullptr : &source.assets.front();
}


// A file name made from a name that may hold characters file names cannot (a skeleton named
// after its root joint, "mixamorig:Hips").
std::string
MakeFileName(const std::string_view name) {
   std::string fileName(name);
   for (char& c : fileName) {
      if (s_InvalidFileNameCharacters.contains(c) || static_cast<unsigned char>(c) < 32) {
         c = '_';
      }
   }
   return fileName;
}


std::string
ToLower(std::string_view text) {
   std::string lower(text);
   std::ranges::transform(lower, lower.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
   });
   return lower;
}


// path with the part from replaced by to, if it is from or inside it: where something inside a
// renamed folder now is. Nothing if path is not inside from.
std::optional<std::filesystem::path>
Reparent(const std::filesystem::path& path, const std::filesystem::path& from, const std::filesystem::path& to) {
   if (path == from) {
      return to;
   }
   const std::filesystem::path relative = path.lexically_relative(from);
   if (relative.empty() || *relative.begin() == "..") {
      return std::nullopt;
   }
   return to / relative;
}


// The .meta file beside a source file (see AssetDatabase.h).
std::filesystem::path
GetMetaPath(const std::filesystem::path& path) {
   std::filesystem::path metaPath = path;
   metaPath += ".meta";
   return metaPath;
}


// text cut to fit width, ending in an ellipsis if it was cut. UTF-8 aware: it only cuts between
// characters.
std::string
FitText(const std::string& text, const float width) {
   if (ImGui::CalcTextSize(text.c_str()).x <= width) {
      return text;
   }
   std::string fitted = text;
   while (!fitted.empty()) {
      do {
         fitted.pop_back();
      } while (!fitted.empty() && (static_cast<unsigned char>(fitted.back()) & 0xC0) == 0x80);
      // The byte popped last may have been the lead byte of a character whose continuation bytes
      // were popped before it, so the string now ends on a whole character.
      if (ImGui::CalcTextSize((fitted + "...").c_str()).x <= width) {
         break;
      }
   }
   return fitted + "...";
}


// Makes the last item a drag source for asset id, showing label while it is dragged.
void
DragAsset(const AssetId id, const std::string& label) {
   if (ImGui::BeginDragDropSource()) {
      ImGui::SetDragDropPayload(AssetPayloadType, &id, sizeof(id));
      ImGui::TextUnformatted(label.c_str());
      ImGui::EndDragDropSource();
   }
}


// The joint whose movement becomes root motion, chosen from the model's joints, indented to
// show the hierarchy. A joint named in the settings but not in the list (the model has not
// compiled, or no longer has it) is still shown, so that it is not lost by opening the combo.
void
DrawRootJointRow(std::string& joint, const std::span<const AssetBrowserPanel::JointChoice> joints) {
   Widgets::SetNextRowTooltip("The joint whose movement moves the character: usually the topmost joint (often called root), or the hips if there is nothing above them. None for no root motion.");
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
}


// Rows for root motion settings, in a PropertyTable.
void
DrawRootMotionRows(RootMotionSettings& settings, const std::span<const AssetBrowserPanel::JointChoice> joints) {
   DrawRootJointRow(settings.joint, joints);

   Widgets::SetNextRowTooltip("Which axes of the joint's movement, in model space, move the character. Usually X and Z, leaving the vertical in the pose.");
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

   static constexpr std::array<const char*, 3> rotations = {"None", "Yaw", "Full"};
   int rotation = static_cast<int>(settings.mask.rotation);
   Widgets::SetNextRowTooltip("How much of the joint's turning turns the character: none, its turning about the up axis, or all of it.");
   if (Widgets::Combo("Rotation", rotation, rotations)) {
      settings.mask.rotation = static_cast<RootMotionRotation>(rotation);
   }

   Widgets::SetNextRowTooltip("Take the movement out and throw it away, so that the clip plays in place.");
   Widgets::Checkbox("Discard", settings.isDiscarded);
}


// Rows for making a clip additive, in a PropertyTable. clips names the model's clips, to choose
// a reference clip from.
void
DrawAdditiveRows(AdditiveSettings& settings, const std::span<const std::string> clips) {
   static constexpr std::array<const char*, 2> references = {"Rest Pose", "Clip Frame"};
   int reference = static_cast<int>(settings.reference);
   Widgets::SetNextRowTooltip("The pose the clip's movement is measured from: the skeleton's rest pose, or a frame of a clip, such as the idle a lean was made on top of.");
   if (Widgets::Combo("Reference", reference, references)) {
      settings.reference = static_cast<AdditiveReference>(reference);
   }
   if (settings.reference != AdditiveReference::ClipFrame) {
      return;
   }

   Widgets::SetNextRowTooltip("The clip whose frame the movement is measured from. It must be of the same skeleton.");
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
   Widgets::SetNextRowTooltip("Which frame of the reference clip, in seconds from its start.");
   Widgets::Float("Reference Time", settings.time, {.speed = 0.01f, .min = 0.0f, .max = 1000.0f, .format = "%.2f s"});
}


// One clip's import settings: its own root motion, if it overrides the model's, and whether it
// is additive. Its events are edited in the clip viewer, where they can be placed while watching
// the clip.
void
DrawClipSettingsRows(ClipImportSettings& settings, const RootMotionSettings& modelRootMotion, const std::span<const AssetBrowserPanel::JointChoice> joints, const std::span<const std::string> clips) {
   if (const PropertyTable table("Clip"); table) {
      bool hasOwnRootMotion = settings.rootMotion.has_value();
      Widgets::SetNextRowTooltip("Root motion settings of its own, rather than the model's.");
      if (Widgets::Checkbox("Own Root Motion", hasOwnRootMotion)) {
         settings.rootMotion = hasOwnRootMotion ? std::optional(modelRootMotion) : std::nullopt;
      }
      if (settings.rootMotion) {
         DrawRootMotionRows(*settings.rootMotion, joints);
      }

      bool isAdditive = settings.additive.has_value();
      Widgets::SetNextRowTooltip("Store the clip as its movement away from a reference pose, to be added to other poses by an animation graph's Additive node.");
      if (Widgets::Checkbox("Additive", isAdditive)) {
         settings.additive = isAdditive ? std::optional(AdditiveSettings{}) : std::nullopt;
      }
      if (settings.additive) {
         DrawAdditiveRows(*settings.additive, clips);
      }
   }
   if (!settings.events.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::Text("%zu event%s, edited in the clip viewer", settings.events.size(), settings.events.size() == 1 ? "" : "s");
   }
   if (!settings.warpWindows.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::Text("%zu warp window%s, edited in the clip viewer", settings.warpWindows.size(), settings.warpWindows.size() == 1 ? "" : "s");
   }
   if (!settings.curves.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::Text("%zu curve%s, edited in the clip viewer", settings.curves.size(), settings.curves.size() == 1 ? "" : "s");
   }
}


// Gives the settings being edited the clips' events, warp windows and curves as saved. The clip viewer
// edits and saves them itself, so the copy here follows the saved ones: applying it then neither
// applies nor undoes changes made there.
void
SyncClipEvents(ModelImportSettings& edited, const ModelImportSettings& saved) {
   for (auto clip = edited.clips.begin(); clip != edited.clips.end();) {
      const auto savedClip = saved.clips.find(clip->first);
      clip->second.events = savedClip != saved.clips.end() ? savedClip->second.events : std::vector<ClipEvent>{};
      clip->second.warpWindows = savedClip != saved.clips.end() ? savedClip->second.warpWindows : std::vector<ClipWarpWindow>{};
      clip->second.curves = savedClip != saved.clips.end() ? savedClip->second.curves : std::vector<KeyedCurve>{};
      // A clip's settings are kept only while there is something in them.
      clip = clip->second == ClipImportSettings{} ? edited.clips.erase(clip) : std::next(clip);
   }
   for (const auto& [name, clip] : saved.clips) {
      if (!clip.events.empty()) {
         edited.clips[name].events = clip.events;
      }
      if (!clip.warpWindows.empty()) {
         edited.clips[name].warpWindows = clip.warpWindows;
      }
      if (!clip.curves.empty()) {
         edited.clips[name].curves = clip.curves;
      }
   }
}


// A source's state, as the details pane and a tile's tooltip say it.
void
DrawSourceState(const AssetSource& source, const bool isBeingCompiled) {
   switch (source.state) {
      case AssetSourceState::Compiled:
         ImGui::TextDisabled("Compiled, %zu asset%s", source.assets.size(), source.assets.size() == 1 ? "" : "s");
         break;
      case AssetSourceState::Stale: {
         const ScopedColor color(ImGuiCol_Text, Theme::Warning);
         ImGui::TextUnformatted("Not compiled since it last changed");
         break;
      }
      case AssetSourceState::Failed: {
         const ScopedColor color(ImGuiCol_Text, Theme::Error);
         ImGui::TextWrapped("Failed to compile: %s", source.error.c_str());
         break;
      }
   }
   // What is shown above is from before the compile, which replaces it once it is done.
   if (isBeingCompiled) {
      ImGui::TextDisabled("Compiling...");
   }
}

}


bool
AssetBrowserPanel::Selection::IsEmpty() const {
   return path.empty() && asset.IsNull();
}


AssetBrowserPanel::AssetBrowserPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, AssetDatabase& database, const NodeRegistry& graphNodes, const std::span<const NewGraphKind> graphKinds, const ComponentRegistry& components, const uint32_t framesInFlight, Toasts& toasts, Callbacks callbacks)
: Panel("Assets", PKZL_ICON_FOLDERS)
, m_Database(database)
, m_GraphNodes(graphNodes)
, m_Components(components)
, m_GraphKinds(graphKinds)
, m_Toasts(toasts)
, m_Callbacks(std::move(callbacks))
, m_Thumbnails(device, imGuiRenderer, assets, database, framesInFlight) {
   ScanFolder();
}


AssetBrowserPanel::~AssetBrowserPanel() = default;


void
AssetBrowserPanel::InvalidateAssets(const std::span<const AssetId> ids) {
   // The skeletons may have changed. Read again when next drawn.
   m_JointsSource = {};
   m_Thumbnails.Invalidate(ids);
}


void
AssetBrowserPanel::Render(CommandList& commandList, const uint32_t inFlightIndex) {
   m_Thumbnails.Render(commandList, inFlightIndex);
}


// A folder that cannot be read is skipped, with what could be read kept: a folder the user has
// no permission for should not hide the rest.
void
AssetBrowserPanel::ScanFolder() {
   m_LastScanTime = std::chrono::steady_clock::now();
   m_Folders.clear();
   const std::filesystem::path& assets = m_Database.GetAssetsDirectory();
   std::error_code error;
   for (auto entry = std::filesystem::recursive_directory_iterator(assets, std::filesystem::directory_options::skip_permission_denied, error); !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error)) {
      std::error_code typeError;
      if (entry->is_directory(typeError)) {
         m_Folders.push_back(entry->path().lexically_relative(assets));
      }
   }
   std::ranges::sort(m_Folders);
}


AssetBrowserPanel::FolderNode
AssetBrowserPanel::BuildFolderTree() const {
   FolderNode root{.name = "Assets"};
   const auto findOrAdd = [&](const std::filesystem::path& path) -> FolderNode& {
      FolderNode* node = &root;
      std::filesystem::path nodePath;
      for (const std::filesystem::path& part : path) {
         nodePath /= part;
         const std::string name = Filesystem::ToUtf8(part);
         auto found = std::ranges::find(node->folders, name, &FolderNode::name);
         if (found == node->folders.end()) {
            found = node->folders.insert(node->folders.end(), FolderNode{.name = name, .path = nodePath});
         }
         node = &*found;
      }
      return *node;
   };
   for (const std::filesystem::path& folder : m_Folders) {
      findOrAdd(folder);
   }
   // The database may know of a folder before the next scan does.
   for (const AssetSource& source : m_Database.GetSources()) {
      FolderNode& folder = findOrAdd(source.path.parent_path());
      if (IsModelImporter(source.importer)) {
         folder.models.push_back(&source);
      }
   }
   return root;
}


void
AssetBrowserPanel::SetLocation(Location location) {
   if (location != m_Location) {
      m_Location = std::move(location);
      m_IsLocationRevealRequested = true;
   }
}


// Changing files changes what the panes are drawn from, so buttons and menus only note what was
// asked for, and it is done once the panel has been drawn. Renames and deletions are the
// exceptions: they only change files on disk, which nothing drawn this frame refers to, and the
// panes are drawn from the database, which is refreshed afterwards.
void
AssetBrowserPanel::OnImGui(EditorContext&) {
   if (m_IsScanRequested || std::chrono::steady_clock::now() - m_LastScanTime > s_ScanInterval) {
      m_IsScanRequested = false;
      ScanFolder();
   }
   // A model whose file has gone takes the browser back to its folder.
   if (!m_Location.model.IsNull() && m_Database.FindSource(m_Location.model) == nullptr) {
      SetLocation({.folder = m_Location.folder});
   }
   const FolderNode root = BuildFolderTree();

   DrawToolbar();
   const ImGuiTableFlags tableFlags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
   if (ImGui::BeginTable("AssetBrowser", 3, tableFlags, ImGui::GetContentRegionAvail())) {
      ImGui::TableSetupColumn("Folders", ImGuiTableColumnFlags_WidthStretch, 0.2f);
      ImGui::TableSetupColumn("Content", ImGuiTableColumnFlags_WidthStretch, 0.55f);
      ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 0.25f);
      ImGui::TableNextRow();

      ImGui::TableNextColumn();
      if (ImGui::BeginChild("Folders")) {
         DrawFolderPane(root);
      }
      ImGui::EndChild();

      ImGui::TableNextColumn();
      if (ImGui::BeginChild("Content")) {
         DrawContentPane(root);
      }
      ImGui::EndChild();

      ImGui::TableNextColumn();
      if (ImGui::BeginChild("Details")) {
         DrawDetailsPane();
      }
      ImGui::EndChild();

      ImGui::EndTable();
   }
   DrawDeleteConfirmation();
   DrawUnappliedSettingsPopup();

   if (std::exchange(m_IsRefreshRequested, false)) {
      m_Callbacks.onRefresh();
   }
   // The refresh that finds a new file may wait for a compile under way, so it is looked for
   // until it is found.
   if (m_CreatedFile) {
      const auto source = std::ranges::find(m_Database.GetSources(), m_CreatedFile->path, &AssetSource::path);
      if (source != m_Database.GetSources().end()) {
         const CreatedFile created = *std::exchange(m_CreatedFile, std::nullopt);
         SetLocation({.folder = created.path.parent_path()});
         m_Selection = {.path = created.path};
         if (created.isRenameWanted) {
            StartRename(created.path);
         }
         if (created.isOpenWanted) {
            if (source->importer == AssetImporter::Material) {
               m_Callbacks.onOpenMaterial(source->id);
            } else if (source->importer == AssetImporter::Ragdoll) {
               m_Callbacks.onOpenRagdoll(source->id);
            } else if (source->importer == AssetImporter::Mask) {
               m_Callbacks.onOpenBoneMask(source->id);
            }
         }
      }
   }
   if (std::exchange(m_IsApplyRequested, false)) {
      ApplySettings();
   }
   if (const std::optional<AssetId> source = std::exchange(m_ReimportRequest, std::nullopt)) {
      m_Callbacks.onCompile({&*source, 1});
   }
}


bool
AssetBrowserPanel::IsBeingCompiled(const AssetSource& source) const {
   return m_Database.IsCompiling(source.id);
}


// Up and the path to where the content pane is, then, at the right, what runs in the background,
// the search box and the tile size.
void
AssetBrowserPanel::DrawToolbar() {
   {
      const bool isAtRoot = m_Location.folder.empty() && m_Location.model.IsNull();
      const ScopedDisabled disabled(isAtRoot);
      if (Widgets::IconButton("Up", DuotoneIcons::ArrowUp, "Up to the folder above (Backspace)")) {
         SetLocation(m_Location.model.IsNull() ? Location{.folder = m_Location.folder.parent_path()} : Location{.folder = m_Location.folder});
      }
   }
   ImGui::SameLine();
   DrawBreadcrumbs();

   const float searchWidth = 160.0_lp;
   const float sizeWidth = 90.0_lp;
   const float spacing = ImGui::GetStyle().ItemSpacing.x;
   const float buttonWidth = ImGui::GetFrameHeight();
   std::string status;
   if (m_Database.IsCompiling()) {
      const CompileProgress progress = m_Database.GetCompileProgress();
      status = std::format("Compiling {}/{}", progress.importedCount, progress.sourceCount);
   }
   const std::size_t orphanCount = m_Database.GetOrphanedMetaFiles().size();
   const std::string orphans = orphanCount > 0 ? std::format(PKZL_ICON_WARNING " {}", orphanCount) : std::string();
   float rightWidth = searchWidth + sizeWidth + buttonWidth * 2.0f + spacing * 4.0f;
   if (!status.empty()) {
      rightWidth += ImGui::CalcTextSize(status.c_str()).x + spacing;
   }
   if (!orphans.empty()) {
      rightWidth += ImGui::CalcTextSize(orphans.c_str()).x + spacing;
   }
   ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - rightWidth));

   if (!status.empty()) {
      ImGui::AlignTextToFramePadding();
      ImGui::TextDisabled("%s", status.c_str());
      ImGui::SetItemTooltip("Sources are being compiled in the background. Those being compiled cannot be changed, and no file can be renamed or deleted, until it is done.");
      ImGui::SameLine();
   }
   if (!orphans.empty()) {
      ImGui::AlignTextToFramePadding();
      {
         const ScopedColor color(ImGuiCol_Text, Theme::Warning);
         ImGui::TextUnformatted(orphans.c_str());
      }
      if (ImGui::BeginItemTooltip()) {
         ImGui::Text("%zu .meta file%s with no source file beside %s. If a source was moved, move its .meta with it to keep its id, and every reference to its assets.", orphanCount, orphanCount == 1 ? "" : "s", orphanCount == 1 ? "it" : "them");
         for (const std::filesystem::path& path : m_Database.GetOrphanedMetaFiles()) {
            ImGui::BulletText("%s", Filesystem::ToUtf8(path).c_str());
         }
         ImGui::EndTooltip();
      }
      ImGui::SameLine();
   }
   ImGui::SetNextItemWidth(searchWidth);
   ImGui::InputTextWithHint("##Search", PKZL_ICON_MAGNIFYING_GLASS " Search", &m_Search);
   ImGui::SetItemTooltip("Show only what has this in its name.");
   ImGui::SameLine();
   ImGui::SetNextItemWidth(sizeWidth);
   ImGui::SliderFloat("##Size", &m_ThumbnailSize, 48.0f, 160.0f, "%.0f px");
   ImGui::SetItemTooltip("The size of the tiles.");
   ImGui::SameLine();
   if (Widgets::IconButton("Refresh", DuotoneIcons::ArrowsClockwise, "Look for new, changed and removed files in the Assets folder, and compile what changed. The editor also does this whenever its window regains focus.")) {
      m_IsRefreshRequested = true;
      m_IsScanRequested = true;
   }
   ImGui::SameLine();
   if (Widgets::IconButton("ReimportAll", DuotoneIcons::ArrowsCounterClockwise, "Reimport All: compile every source again, whether it changed or not.")) {
      std::vector<AssetId> sources;
      for (const AssetSource& source : m_Database.GetSources()) {
         sources.push_back(source.id);
      }
      m_Callbacks.onCompile(sources);
   }
}


// Each part of the path is a button that goes there.
void
AssetBrowserPanel::DrawBreadcrumbs() {
   std::vector<std::pair<std::string, Location>> crumbs = {{"Assets", Location{}}};
   std::filesystem::path path;
   for (const std::filesystem::path& part : m_Location.folder) {
      path /= part;
      crumbs.emplace_back(Filesystem::ToUtf8(part), Location{.folder = path});
   }
   if (const AssetSource* model = m_Location.model.IsNull() ? nullptr : m_Database.FindSource(m_Location.model)) {
      crumbs.emplace_back(Filesystem::ToUtf8(model->path.filename()), m_Location);
   }
   const ScopedStyle spacing(ImGuiStyleVar_ItemSpacing, ImVec2(2.0_lp, ImGui::GetStyle().ItemSpacing.y));
   const ScopedColor button(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
   for (std::size_t index = 0; index < crumbs.size(); ++index) {
      const ScopedId id(static_cast<int>(index));
      if (index > 0) {
         ImGui::SameLine();
         ImGui::AlignTextToFramePadding();
         ImGui::TextDisabled(PKZL_ICON_CARET_RIGHT);
         ImGui::SameLine();
      }
      const bool isLast = index + 1 == crumbs.size();
      const ScopedColor text(ImGuiCol_Text, isLast ? Theme::Text : Theme::TextMuted);
      if (ImGui::Button(crumbs[index].first.c_str())) {
         SetLocation(crumbs[index].second);
      }
   }
}


void
AssetBrowserPanel::DrawFolderPane(const FolderNode& root) {
   DrawFolderNode(root);
   m_IsLocationRevealRequested = false;
}


// The Assets folder is always open. Going somewhere from the content pane opens the folders down
// to it, so that the folder pane shows where the content pane is.
void
AssetBrowserPanel::DrawFolderNode(const FolderNode& node) {
   const ScopedId id(node.name.c_str());
   const bool isRoot = node.path.empty();
   const bool isLocation = m_Location.model.IsNull() && m_Location.folder == node.path;
   ImGuiTreeNodeFlags flags = s_RowFlags | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
   if (isRoot) {
      flags |= ImGuiTreeNodeFlags_DefaultOpen;
   }
   if (node.folders.empty() && node.models.empty()) {
      flags |= ImGuiTreeNodeFlags_Leaf;
   }
   if (isLocation) {
      flags |= ImGuiTreeNodeFlags_Selected;
   }
   const bool isAboveLocation = !isLocation && Reparent(m_Location.folder, node.path, node.path).has_value();
   if (m_IsLocationRevealRequested && (isAboveLocation || (!m_Location.model.IsNull() && m_Location.folder == node.path))) {
      ImGui::SetNextItemOpen(true);
   }
   bool isOpen = false;
   {
      const ScopedTreeRowStyle rowStyle;
      isOpen = ImGui::TreeNodeEx("##Folder", flags, "%s %s", isRoot ? PKZL_ICON_FOLDERS : PKZL_ICON_FOLDER_SIMPLE, node.name.c_str());
   }
   if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
      SetLocation({.folder = node.path});
   }
   if (ImGui::BeginPopupContextItem("FolderMenu")) {
      DrawNewMenu(node.path);
      ImGui::Separator();
      const std::optional<std::string> blocker = GetChangeBlocker(node.path);
      if (ImGui::MenuItem(PKZL_ICON_PENCIL_SIMPLE " Rename", nullptr, false, !blocker)) {
         SetLocation({.folder = node.path.parent_path()});
         StartRename(node.path);
      }
      if (blocker) {
         ImGui::SetItemTooltip("%s", blocker->c_str());
      }
      if (ImGui::MenuItem(PKZL_ICON_TRASH " Delete", nullptr, false, !blocker)) {
         m_DeletePath = node.path;
      }
      if (blocker) {
         ImGui::SetItemTooltip("%s", blocker->c_str());
      }
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_ARROW_SQUARE_OUT " Show in File Manager")) {
         OpenWithDefaultApplication(Filesystem::ToUtf8(m_Database.GetAssetsDirectory() / node.path));
      }
      ImGui::EndPopup();
   }
   if (!isOpen) {
      return;
   }
   for (const FolderNode& folder : node.folders) {
      DrawFolderNode(folder);
   }
   for (const AssetSource* model : node.models) {
      const ScopedId modelId(model);
      ImGuiTreeNodeFlags modelFlags = s_RowFlags | ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
      if (m_Location.model == model->id) {
         modelFlags |= ImGuiTreeNodeFlags_Selected;
      }
      const std::string name = Filesystem::ToUtf8(model->path.filename());
      {
         const ScopedTreeRowStyle rowStyle;
         ImGui::TreeNodeEx("##Model", modelFlags, "%s %s", PKZL_ICON_CUBE, name.c_str());
      }
      if (ImGui::IsItemClicked()) {
         SetLocation({.folder = node.path, .model = model->id});
      }
      ImGui::SetItemTooltip("The assets compiled from this model file.");
   }
   ImGui::TreePop();
}


std::vector<AssetBrowserPanel::Item>
AssetBrowserPanel::GatherItems(const FolderNode& root) const {
   std::vector<Item> items;
   if (const AssetSource* model = m_Location.model.IsNull() ? nullptr : m_Database.FindSource(m_Location.model)) {
      for (const AssetInfo& asset : model->assets) {
         items.push_back({.kind = ItemKind::Asset, .name = asset.name, .source = model, .asset = &asset});
      }
      // By type, so that a model's many meshes, clips and textures are each together.
      std::ranges::stable_sort(items, {}, [](const Item& item) {
         return item.asset->type;
      });
   } else {
      const FolderNode* node = &root;
      for (const std::filesystem::path& part : m_Location.folder) {
         const auto found = std::ranges::find(node->folders, Filesystem::ToUtf8(part), &FolderNode::name);
         if (found == node->folders.end()) {
            node = nullptr;
            break;
         }
         node = &*found;
      }
      if (node != nullptr) {
         for (const FolderNode& folder : node->folders) {
            items.push_back({.kind = ItemKind::Folder, .name = folder.name, .path = folder.path});
         }
      }
      const std::size_t fileStart = items.size();
      for (const AssetSource& source : m_Database.GetSources()) {
         if (source.path.parent_path() == m_Location.folder) {
            items.push_back({.kind = IsModelImporter(source.importer) ? ItemKind::Model : ItemKind::Source, .name = Filesystem::ToUtf8(source.path.stem()), .path = source.path, .source = &source, .asset = FindMainAsset(source)});
         }
      }
      // Folders first, as file managers have them, then everything else by name.
      std::ranges::sort(items.begin() + static_cast<std::ptrdiff_t>(fileStart), items.end(), {}, [](const Item& item) {
         return ToLower(item.name);
      });
   }
   if (!m_Search.empty()) {
      const std::string search = ToLower(m_Search);
      std::erase_if(items, [&](const Item& item) {
         return !ToLower(item.name).contains(search);
      });
   }
   return items;
}


void
AssetBrowserPanel::DrawContentPane(const FolderNode& root) {
   const std::vector<Item> items = GatherItems(root);
   if (items.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      if (!m_Search.empty()) {
         ImGui::TextWrapped("Nothing here has \"%s\" in its name.", m_Search.c_str());
      } else if (!m_Location.model.IsNull()) {
         ImGui::TextWrapped("Nothing has been compiled from this model yet.");
      } else if (m_Location.folder.empty() && m_Database.GetSources().empty()) {
         ImGui::TextWrapped("No assets. Put glTF models (.gltf, .glb), FBX models (.fbx) and HDR panoramas (.hdr) in the project's Assets folder, or right-click here to make a material, an animation graph or a bone mask.");
      } else {
         ImGui::TextWrapped("This folder is empty. Right-click to make something in it.");
      }
   }

   // Tiles are laid out in rows, as many to a row as fit.
   const float thumbnailSize = std::round(m_ThumbnailSize * GetUiScale());
   const ImGuiStyle& style = ImGui::GetStyle();
   const float tileWidth = std::max(thumbnailSize + style.FramePadding.x * 2.0f, 64.0_lp);
   const float available = ImGui::GetContentRegionAvail().x;
   const int columns = std::max(1, static_cast<int>((available + style.ItemSpacing.x) / (tileWidth + style.ItemSpacing.x)));
   for (std::size_t index = 0; index < items.size(); ++index) {
      if (index % static_cast<std::size_t>(columns) != 0) {
         ImGui::SameLine();
      }
      DrawItem(items[index], tileWidth, thumbnailSize);
   }

   // Clicking where there is no tile clears the selection.
   if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered()) {
      m_Selection = {};
   }
   if (ImGui::BeginPopupContextWindow("ContentMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
      if (m_Location.model.IsNull()) {
         DrawNewMenu(m_Location.folder);
         ImGui::Separator();
      } else if (ImGui::MenuItem(PKZL_ICON_ARROWS_COUNTER_CLOCKWISE " Reimport")) {
         m_ReimportRequest = m_Location.model;
      }
      if (ImGui::MenuItem(PKZL_ICON_ARROW_SQUARE_OUT " Show in File Manager")) {
         OpenWithDefaultApplication(Filesystem::ToUtf8(m_Database.GetAssetsDirectory() / m_Location.folder));
      }
      if (ImGui::MenuItem(PKZL_ICON_ARROWS_CLOCKWISE " Refresh")) {
         m_IsRefreshRequested = true;
         m_IsScanRequested = true;
      }
      ImGui::EndPopup();
   }
   HandleContentKeys(items);
}


// The keys a file manager has: Enter opens, F2 renames, Delete deletes, Backspace goes up. Only
// while the content pane has the focus, and nothing in it, such as the name being typed, has the
// keyboard.
void
AssetBrowserPanel::HandleContentKeys(const std::vector<Item>& items) {
   if (!ImGui::IsWindowFocused() || ImGui::GetIO().WantTextInput || !m_RenamePath.empty()) {
      return;
   }
   if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && (!m_Location.folder.empty() || !m_Location.model.IsNull())) {
      SetLocation(m_Location.model.IsNull() ? Location{.folder = m_Location.folder.parent_path()} : Location{.folder = m_Location.folder});
      return;
   }
   if (m_Selection.IsEmpty()) {
      return;
   }
   const auto selected = std::ranges::find_if(items, [&](const Item& item) {
      return item.kind == ItemKind::Asset ? m_Selection.asset == item.asset->id : m_Selection.path == item.path;
   });
   if (selected == items.end()) {
      return;
   }
   if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
      OpenItem(*selected);
   } else if (IsFileItem(*selected) && !GetChangeBlocker(selected->path)) {
      if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
         StartRename(selected->path);
      } else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
         m_DeletePath = selected->path;
      }
   }
}


// A tile: the thumbnail (or icon), the name, and what it is. A source that failed to compile, or
// has not been, is marked in its corner.
void
AssetBrowserPanel::DrawItem(const Item& item, const float tileWidth, const float thumbnailSize) {
   // The ID must be the same every frame for ImGui to follow hovering and double-clicks. An
   // asset's entry in the database stays put; the items are rebuilt each frame, so a file is
   // known by its path instead.
   const std::string pathId = item.kind == ItemKind::Asset ? std::string() : Filesystem::ToUtf8(item.path.generic_u8string());
   const ScopedId id = item.kind == ItemKind::Asset ? ScopedId(static_cast<const void*>(item.asset)) : ScopedId(pathId.c_str());
   const ImGuiStyle& style = ImGui::GetStyle();
   const float lineHeight = ImGui::GetTextLineHeight();
   const float padding = style.FramePadding.y;
   const ImVec2 tileSize(tileWidth, padding * 3.0f + thumbnailSize + lineHeight * 2.0f);
   const Selection selection = item.kind == ItemKind::Asset ? Selection{.asset = item.asset->id} : Selection{.path = item.path};
   const bool isSelected = selection == m_Selection;
   const bool isRenaming = IsFileItem(item) && !m_RenamePath.empty() && item.path == m_RenamePath;

   const ImVec2 topLeft = ImGui::GetCursorScreenPos();
   ImGui::SetNextItemAllowOverlap();
   if (ImGui::Selectable("##Tile", isSelected, ImGuiSelectableFlags_AllowDoubleClick, tileSize)) {
      m_Selection = selection;
      if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
         OpenItem(item);
      }
   }
   if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
      m_Selection = selection;
   }
   const bool isHovered = ImGui::IsItemHovered();

   // Dragging: an asset, or a file by its main asset (a model file drags its model).
   if (const AssetInfo* dragged = item.asset; dragged != nullptr && IsDraggable(dragged->type)) {
      DragAsset(dragged->id, item.name);
   }
   if (ImGui::BeginPopupContextItem("ItemMenu")) {
      DrawItemMenu(item);
      ImGui::EndPopup();
   }
   if (isHovered && !isRenaming && ImGui::BeginItemTooltip()) {
      ImGui::TextUnformatted(item.kind == ItemKind::Asset ? item.name.c_str() : Filesystem::ToUtf8(item.path.filename()).c_str());
      ImGui::TextDisabled("%s", GetItemTypeName(item).c_str());
      if (item.source != nullptr && item.kind != ItemKind::Asset) {
         DrawSourceState(*item.source, IsBeingCompiled(*item.source));
      }
      if (const std::optional<std::string_view> hint = GetOpenHint(item)) {
         ImGui::TextUnformatted(hint->data(), hint->data() + hint->size());
      }
      ImGui::EndTooltip();
   }

   // The picture, centred in the square above the name.
   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   const ImVec2 pictureMin(topLeft.x + (tileWidth - thumbnailSize) * 0.5f, topLeft.y + padding);
   const ImVec2 pictureMax(pictureMin.x + thumbnailSize, pictureMin.y + thumbnailSize);
   std::optional<AssetThumbnails::Thumbnail> thumbnail;
   if (item.asset != nullptr && (item.kind == ItemKind::Asset || item.kind == ItemKind::Model || item.source->importer == AssetImporter::Material || item.source->importer == AssetImporter::Texture) && ImGui::IsRectVisible(pictureMin, pictureMax)) {
      thumbnail = m_Thumbnails.Find(item.asset->id, item.asset->type);
   }
   if (thumbnail) {
      drawList.AddRectFilled(pictureMin, pictureMax, ImGui::GetColorU32(Theme::Background0), style.FrameRounding);
      drawList.AddImage(thumbnail->texture, pictureMin, pictureMax, thumbnail->uv0, thumbnail->uv1);
   } else {
      const float iconSize = std::round(thumbnailSize * 0.6f);
      const ImVec2 iconMin(pictureMin.x + (thumbnailSize - iconSize) * 0.5f, pictureMin.y + (thumbnailSize - iconSize) * 0.5f);
      Widgets::DrawIcon(drawList, iconMin, iconSize, GetItemIcon(item), ImGui::GetColorU32(Theme::IconForeground), ImGui::GetColorU32(Theme::IconBackground));
   }
   // A model file is a folder of assets: a small folder in its corner says so.
   if (item.kind == ItemKind::Model) {
      const float badgeSize = std::round(thumbnailSize * 0.28f);
      Widgets::DrawIcon(drawList, ImVec2(pictureMax.x - badgeSize, pictureMax.y - badgeSize), badgeSize, DuotoneIcons::FolderSimple, ImGui::GetColorU32(Theme::IconForeground), ImGui::GetColorU32(Theme::IconBackground));
   }
   if (item.source != nullptr && item.kind != ItemKind::Asset) {
      const bool isBeingCompiled = IsBeingCompiled(*item.source);
      if (isBeingCompiled || item.source->state != AssetSourceState::Compiled) {
         const char* mark = isBeingCompiled ? PKZL_ICON_HOURGLASS_MEDIUM : item.source->state == AssetSourceState::Failed ? PKZL_ICON_WARNING_CIRCLE
                                                                                                                          : PKZL_ICON_CLOCK_COUNTER_CLOCKWISE;
         const ImVec4 color = isBeingCompiled ? Theme::TextMuted : item.source->state == AssetSourceState::Failed ? Theme::Error
                                                                                                                  : Theme::Warning;
         drawList.AddText(pictureMin, ImGui::GetColorU32(color), mark);
      }
   }

   // The name, and what it is, centred under the picture. The name being typed replaces the name.
   const float textWidth = tileWidth - style.FramePadding.x;
   const float nameY = pictureMax.y + padding;
   if (isRenaming) {
      ImGui::SetCursorScreenPos(ImVec2(topLeft.x, nameY - style.FramePadding.y));
      ImGui::SetNextItemWidth(tileWidth);
      if (std::exchange(m_IsRenameFocusRequested, false)) {
         ImGui::SetKeyboardFocusHere();
      }
      const bool isEntered = ImGui::InputText("##Rename", &m_RenameText, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
      if (isEntered) {
         CommitRename();
      } else if (ImGui::IsItemDeactivated()) {
         // Escape cancels; clicking elsewhere keeps what was typed, as a file manager does.
         if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_RenamePath.clear();
         } else {
            CommitRename();
         }
      }
      // Put the layout back where the tile left it. Moving the cursor back by hand is not enough:
      // ImGui rejects a cursor moved past the content it has seen unless an item follows, and the
      // tile being renamed is often the last in the window (a newly created file). A dummy the
      // size of the tile, at its corner, lays out exactly as the tile's selectable did.
      ImGui::SetCursorScreenPos(topLeft);
      ImGui::Dummy(tileSize);
   } else {
      const std::string name = FitText(item.name, textWidth);
      const float nameWidth = ImGui::CalcTextSize(name.c_str()).x;
      drawList.AddText(ImVec2(topLeft.x + (tileWidth - nameWidth) * 0.5f, nameY), ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
   }
   const std::string typeName = FitText(GetItemTypeName(item), textWidth);
   const float typeWidth = ImGui::CalcTextSize(typeName.c_str()).x;
   drawList.AddText(ImVec2(topLeft.x + (tileWidth - typeWidth) * 0.5f, nameY + lineHeight), ImGui::GetColorU32(Theme::TextMuted), typeName.c_str());
}


void
AssetBrowserPanel::DrawItemMenu(const Item& item) {
   if (GetOpenHint(item) && (item.kind != ItemKind::Asset || item.asset->type == AssetType::Clip || item.asset->type == AssetType::Material || AssetViewerPanel::CanView(item.asset->type))) {
      if (ImGui::MenuItem(PKZL_ICON_ARROW_SQUARE_OUT " Open", "Enter")) {
         OpenItem(item);
      }
   }
   if (IsFileItem(item)) {
      const std::optional<std::string> blocker = GetChangeBlocker(item.path);
      if (ImGui::MenuItem(PKZL_ICON_PENCIL_SIMPLE " Rename", "F2", false, !blocker)) {
         StartRename(item.path);
      }
      if (blocker) {
         ImGui::SetItemTooltip("%s", blocker->c_str());
      }
      if (ImGui::MenuItem(PKZL_ICON_TRASH " Delete", "Delete", false, !blocker)) {
         m_DeletePath = item.path;
      }
      if (blocker) {
         ImGui::SetItemTooltip("%s", blocker->c_str());
      }
   }

   if (item.kind == ItemKind::Asset && item.asset->type == AssetType::Skeleton) {
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_CIRCLE_HALF " New Bone Mask")) {
         CreateMask(item.source->path.parent_path(), std::format("{} Mask", item.asset->name), item.asset->id, true);
      }
      ImGui::SetItemTooltip("Start a bone mask for this skeleton, in a new file beside the model, and open it in the bone mask editor.");
      if (ImGui::MenuItem(PKZL_ICON_PERSON_SIMPLE " New Ragdoll")) {
         CreateRagdoll(*item.source, *item.asset);
      }
      ImGui::SetItemTooltip("Start a ragdoll for this skeleton, fitted to the meshes skinned to it, in a new file beside the model, and open it in the ragdoll editor.");
   }
   if (item.kind == ItemKind::Asset && item.asset->type == AssetType::Material) {
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_PALETTE " New Material From This")) {
         try {
            MaterialAsset material = ReadAssetFile<MaterialAsset>(m_Database.GetCompiledDirectory(), item.asset->id);
            material.name.clear();
            CreateMaterial(item.source->path.parent_path(), item.asset->name, material, true);
         } catch (const std::exception& e) {
            m_Toasts.Show(std::format("Cannot copy the material '{}': {}", item.asset->name, e.what()), ToastKind::Error);
         }
      }
      ImGui::SetItemTooltip("Copy this material into a material file beside the model, which can be edited, and given to the model's meshes in their material slots.");
   }

   ImGui::Separator();
   if (item.source != nullptr && item.kind != ItemKind::Asset) {
      if (ImGui::MenuItem(PKZL_ICON_ARROWS_COUNTER_CLOCKWISE " Reimport")) {
         m_ReimportRequest = item.source->id;
      }
   }
   if (item.kind == ItemKind::Asset || item.source != nullptr) {
      if (ImGui::MenuItem(PKZL_ICON_COPY " Copy Id")) {
         ImGui::SetClipboardText(std::format("{}", item.kind == ItemKind::Asset ? item.asset->id : item.source->id).c_str());
      }
      ImGui::SetItemTooltip("Copy the %s's id, which scenes and other assets refer to it by.", item.kind == ItemKind::Asset ? "asset" : "source");
   }
   if (IsFileItem(item) && ImGui::MenuItem(PKZL_ICON_ARROW_SQUARE_OUT " Show in File Manager")) {
      // The folder holding a file, since opening the file itself would open it in another program.
      const std::filesystem::path folder = item.kind == ItemKind::Folder ? item.path : item.path.parent_path();
      OpenWithDefaultApplication(Filesystem::ToUtf8(m_Database.GetAssetsDirectory() / folder));
   }
}


// What can be made from nothing, in folder. A ragdoll needs a skeleton to be fitted to, so it is
// only made from a skeleton's menu.
void
AssetBrowserPanel::DrawNewMenu(const std::filesystem::path& folder) {
   if (!ImGui::BeginMenu(PKZL_ICON_PLUS " New")) {
      return;
   }
   if (ImGui::MenuItem(PKZL_ICON_FOLDER_SIMPLE " Folder")) {
      CreateFolder(folder);
   }
   ImGui::Separator();
   if (ImGui::MenuItem(PKZL_ICON_PALETTE " Material")) {
      CreateMaterial(folder, "New Material", CreateNewMaterial(), false);
   }
   for (const NewGraphKind& kind : m_GraphKinds) {
      if (ImGui::MenuItem(std::format(PKZL_ICON_GRAPH " {}", kind.label).c_str())) {
         CreateGraph(folder, kind);
      }
   }
   if (ImGui::MenuItem(PKZL_ICON_CIRCLE_HALF " Bone Mask")) {
      CreateMask(folder, "New Bone Mask", {}, false);
   }
   ImGui::SetItemTooltip("A mask with no skeleton yet: drag one onto it in the bone mask editor. New Bone Mask on a skeleton's menu starts one with the skeleton chosen.");
   if (ImGui::MenuItem(PKZL_ICON_PACKAGE " Prefab")) {
      CreatePrefab(folder);
   }
   ImGui::SetItemTooltip("A prefab of one empty entity, to build up in the prefab editor. Create Prefab on an entity's menu in the hierarchy makes one from what is already in the scene.");
   ImGui::EndMenu();
}


void
AssetBrowserPanel::OpenItem(const Item& item) {
   const std::filesystem::path& assets = m_Database.GetAssetsDirectory();
   switch (item.kind) {
      case ItemKind::Folder:
         SetLocation({.folder = item.path});
         m_Selection = {};
         break;
      case ItemKind::Model:
         SetLocation({.folder = item.path.parent_path(), .model = item.source->id});
         m_Selection = {};
         break;
      case ItemKind::Source:
         switch (item.source->importer) {
            case AssetImporter::Graph:
               m_Callbacks.onOpenGraph(assets / item.path);
               break;
            case AssetImporter::Mask:
               m_Callbacks.onOpenBoneMask(item.source->id);
               break;
            case AssetImporter::Material:
               m_Callbacks.onOpenMaterial(item.source->id);
               break;
            case AssetImporter::Ragdoll:
               m_Callbacks.onOpenRagdoll(item.source->id);
               break;
            // A prefab is edited as a scene is, as the document open in the editor.
            case AssetImporter::Scene:
            case AssetImporter::Prefab:
               m_Callbacks.onOpenScene(assets / item.path);
               break;
            // A panorama or image is looked at as the asset it compiles to.
            case AssetImporter::Hdr:
            case AssetImporter::Texture:
               if (!item.source->assets.empty()) {
                  m_Callbacks.onOpenAsset(item.source->assets.front().id, item.source->assets.front().type);
               }
               break;
            default:
               break;
         }
         break;
      case ItemKind::Asset:
         if (item.asset->type == AssetType::Clip) {
            m_Callbacks.onOpenClip(item.asset->id);
         } else if (item.asset->type == AssetType::Material) {
            m_Callbacks.onOpenMaterial(item.asset->id);
         } else if (AssetViewerPanel::CanView(item.asset->type)) {
            m_Callbacks.onOpenAsset(item.asset->id, item.asset->type);
         }
         break;
   }
}


// The details pane shows import settings: what a source's .meta file holds besides its id. It
// shows them only for the source itself, selected in the content pane or entered from the
// folder tree; an asset compiled from a model file shows only which file that is, with a link
// to select it. Anything else gets a line saying what it is, and how it compiled, which is
// where a failed compile's error is read in full. Below that, what uses it (see DrawUsedBy).
void
AssetBrowserPanel::DrawDetailsPane() {
   const AssetInfo* asset = m_Selection.asset.IsNull() ? nullptr : m_Database.FindAsset(m_Selection.asset);
   const AssetSource* source = nullptr;
   if (asset != nullptr) {
      source = m_Database.FindSource(asset->sourceId);
   } else if (!m_Selection.path.empty()) {
      const auto found = std::ranges::find(m_Database.GetSources(), m_Selection.path, &AssetSource::path);
      source = found != m_Database.GetSources().end() ? &*found : nullptr;
   } else if (!m_Location.model.IsNull()) {
      // Inside a model with nothing selected: the model's own settings.
      source = m_Database.FindSource(m_Location.model);
   }

   if (source == nullptr) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      if (!m_Selection.path.empty()) {
         ImGui::TextUnformatted(Filesystem::ToUtf8(m_Selection.path.filename()).c_str());
         ImGui::TextWrapped("No import settings.");
      } else {
         ImGui::TextWrapped("Select a model or image file to see its import settings. Everything else is opened in its own editor, by double-clicking it.");
      }
      return;
   }

   if (asset != nullptr) {
      ImGui::TextUnformatted(asset->name.c_str());
      ImGui::TextDisabled("%s", GetAssetTypeName(asset->type).data());
      // Only a file with other assets in it is worth pointing to: a material file, say, is the
      // asset.
      if (IsModelImporter(source->importer)) {
         ImGui::TextDisabled("From");
         ImGui::SameLine();
         const std::string fileName = Filesystem::ToUtf8(source->path.filename());
         if (ImGui::TextLink(fileName.c_str())) {
            m_Selection = {.path = source->path};
         }
         ImGui::SetItemTooltip("Select the file, to see its import settings.");
      }
      DrawUsedBy({asset, 1});
      return;
   }

   ImGui::TextUnformatted(Filesystem::ToUtf8(source->path.filename()).c_str());
   DrawSourceState(*source, IsBeingCompiled(*source));
   ImGui::Spacing();

   if (IsModelImporter(source->importer)) {
      DrawModelSettings(*source);
   } else if (source->importer == AssetImporter::Texture) {
      DrawTextureSettings(*source);
   } else {
      {
         const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
         ImGui::TextWrapped("No import settings. Double-click it to open it in its editor.");
      }
      if (ImGui::Button(PKZL_ICON_ARROWS_COUNTER_CLOCKWISE " Reimport")) {
         m_ReimportRequest = source->id;
      }
      ImGui::SetItemTooltip("Compile the source again.");
   }
   // Nothing refers to a scene yet, so a scene would only ever say that nothing uses it.
   if (source->importer != AssetImporter::Scene) {
      DrawUsedBy(source->assets);
   }
}


// The users are the sources that list one of the assets among their dependencies, which only
// scenes record so far (see AssetSource::dependencies): a material used by a model's mesh is not
// listed. For a model file, that is the scenes using any of its meshes, materials, clips and the
// rest, each listed once. As of each scene's last compile, so a scene saved since shows its new
// uses once it has compiled again, a moment later.
void
AssetBrowserPanel::DrawUsedBy(const std::span<const AssetInfo> assets) {
   std::vector<const AssetSource*> users;
   for (const AssetInfo& asset : assets) {
      for (const AssetSource* user : m_Database.FindDependents(asset.id)) {
         if (!std::ranges::contains(users, user)) {
            users.push_back(user);
         }
      }
   }
   // In the database's order, which is by path, whichever asset each was found through.
   std::ranges::sort(users, {}, &AssetSource::path);

   ImGui::Spacing();
   ImGui::SeparatorText("Used By");
   if (users.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("No scene uses it.");
      return;
   }
   for (const AssetSource* user : users) {
      ImGui::PushID(user);
      // Only scenes record what they use, so every user is a scene.
      ImGui::TextUnformatted(PKZL_ICON_FILM_SLATE);
      ImGui::SameLine();
      if (ImGui::TextLink(Filesystem::ToUtf8(user->path.stem()).c_str())) {
         SetLocation({.folder = user->path.parent_path()});
         m_Selection = {.path = user->path};
      }
      ImGui::SetItemTooltip("%s\nSelect it; double-click it there to open it.", Filesystem::ToUtf8(user->path.generic_u8string()).c_str());
      ImGui::PopID();
   }
}


// Settings that match the source's are not edits, and nor are those that are as they were taken:
// the source's have then been changed elsewhere, such as by version control.
bool
AssetBrowserPanel::HasUnappliedSettings() const {
   const AssetSource* source = m_Database.FindSource(m_EditedSettingsSource);
   if (source == nullptr) {
      return false;
   }
   if (source->importer == AssetImporter::Texture) {
      return m_EditedTextureSettings != source->textureSettings && m_EditedTextureSettings != m_OriginalTextureSettings;
   }
   // Clips' events are the clip viewer's to change.
   ModelImportSettings edited = m_EditedSettings;
   ModelImportSettings original = m_OriginalSettings;
   SyncClipEvents(edited, source->settings);
   SyncClipEvents(original, source->settings);
   return edited != source->settings && edited != original;
}


std::string
AssetBrowserPanel::GetEditedSettingsName() const {
   const AssetSource* source = m_Database.FindSource(m_EditedSettingsSource);
   return source != nullptr ? Filesystem::ToUtf8(source->path.filename()) : std::string();
}


bool
AssetBrowserPanel::ApplySettings() {
   if (!HasUnappliedSettings()) {
      return true;
   }
   const AssetSource& source = *m_Database.FindSource(m_EditedSettingsSource);
   try {
      if (IsBeingCompiled(source)) {
         throw std::runtime_error("it is being compiled. Apply them again once that is done.");
      }
      if (source.importer == AssetImporter::Texture) {
         m_Database.SetImportSettings(source.id, m_EditedTextureSettings);
      } else {
         SyncClipEvents(m_EditedSettings, source.settings);
         m_Database.SetImportSettings(source.id, m_EditedSettings);
      }
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("The import settings of '{}' were not applied: {}", GetEditedSettingsName(), e.what()), ToastKind::Error);
      return false;
   }
   m_Callbacks.onCompile({&m_EditedSettingsSource, 1});
   return true;
}


// With nothing unapplied, the copy is taken again every time, so that it follows the source's
// settings if they change elsewhere.
bool
AssetBrowserPanel::StartEditingSettings(const AssetSource& source) {
   if (HasUnappliedSettings()) {
      if (m_EditedSettingsSource == source.id) {
         return true;
      }
      if (!m_IsSettingsPopupOpen) {
         m_IsSettingsPopupRequested = true;
      }
      return false;
   }
   m_EditedSettingsSource = source.id;
   m_EditedSettings = source.settings;
   m_EditedTextureSettings = source.textureSettings;
   m_OriginalSettings = source.settings;
   m_OriginalTextureSettings = source.textureSettings;
   return true;
}


void
AssetBrowserPanel::SelectEditedSource() {
   if (const AssetSource* source = m_Database.FindSource(m_EditedSettingsSource)) {
      SetLocation({.folder = source->path.parent_path()});
      m_Selection = {.path = source->path};
   }
}


// What was selected stays selected while this asks, and its settings are shown once the edits have
// been applied or discarded. Cancelling goes back to the edits. So does anything else that closes
// the popup, as the editor's own popup does if it opens over it (see
// AssetEditorPanel::DrawUnappliedEditsPopup), rather than asking again at once.
void
AssetBrowserPanel::DrawUnappliedSettingsPopup() {
   constexpr const char* popupName = "Import Settings Not Applied";
   if (std::exchange(m_IsSettingsPopupRequested, false)) {
      ImGui::OpenPopup(popupName);
      m_IsSettingsPopupOpen = true;
   }
   if (!ImGui::BeginPopupModal(popupName, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      if (m_IsSettingsPopupOpen && !ImGui::IsPopupOpen(popupName)) {
         m_IsSettingsPopupOpen = false;
         SelectEditedSource();
      }
      return;
   }
   const auto close = [this] {
      m_IsSettingsPopupOpen = false;
      ImGui::CloseCurrentPopup();
   };
   const AssetSource* source = m_Database.FindSource(m_EditedSettingsSource);
   // The file may be deleted outside the editor meanwhile, and the edits with it.
   if (source == nullptr) {
      close();
      ImGui::EndPopup();
      return;
   }
   ImGui::TextUnformatted(std::format("The import settings of '{}' have changes that have not been applied.", GetEditedSettingsName()).c_str());
   ImGui::Spacing();
   const bool isBeingCompiled = IsBeingCompiled(*source);
   {
      const ScopedDisabled disabled(isBeingCompiled);
      if (ImGui::Button("Apply & Reimport")) {
         close();
         if (!ApplySettings()) {
            SelectEditedSource();
         }
      }
   }
   if (isBeingCompiled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("It is being compiled. The changes can be applied once that is done.");
   }
   ImGui::SameLine();
   if (ImGui::Button("Discard")) {
      close();
      m_EditedSettingsSource = {};
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      close();
      SelectEditedSource();
   }
   ImGui::EndPopup();
}


void
AssetBrowserPanel::DrawModelSettings(const AssetSource& source) {
   if (!StartEditingSettings(source)) {
      return;
   }
   SyncClipEvents(m_EditedSettings, source.settings);

   if (const PropertyTable table("ImportSettings"); table) {
      Widgets::Float("Scale", m_EditedSettings.scale, {.speed = 0.002f, .min = 0.0001f, .max = 10000.0f, .isLogarithmic = true});
      Widgets::Checkbox("Import Lights", m_EditedSettings.isLightImportEnabled);
      Widgets::SetNextRowTooltip("Make collision meshes from the model, which Convex Hull and Mesh colliders need. Turn off for a detailed model that collides as simple shapes, or not at all, to save compile time and package size. Colliders already using them stop colliding.");
      Widgets::Checkbox("Cook Collision", m_EditedSettings.isCollisionCookingEnabled);
      Widgets::SetNextRowTooltip("How many frames a second animations are resampled at to make clips.");
      Widgets::Float("Clip Sample Rate", m_EditedSettings.clipSampleRate, {.speed = 0.5f, .min = 1.0f, .max = 1000.0f, .format = "%.0f fps"});
      Widgets::SetNextRowTooltip("Give clips curves that say when each foot is planted, found from how the feet move. A Foot Placement component can use them to keep planted feet from sliding.\n\nClips need root motion for their steps to be found: choose a Root Joint. It may be discarded.");
      Widgets::Checkbox("Foot Plant Curves", m_EditedSettings.areFootPlantCurvesMade);
   }
   DrawClipSettings(source);
   if (DrawApplyButtons(source)) {
      m_EditedSettings = source.settings;
   }
}


void
AssetBrowserPanel::DrawTextureSettings(const AssetSource& source) {
   if (!StartEditingSettings(source)) {
      return;
   }
   if (const PropertyTable table("ImportSettings"); table) {
      static constexpr std::array<const char*, 2> colorSpaces = {"Data (linear)", "Color (sRGB)"};
      int colorSpace = static_cast<int>(m_EditedTextureSettings.colorSpace);
      Widgets::SetNextRowTooltip("Whether the image holds colors (base color, emission), which are stored in sRGB, or data (normals, roughness, metalness, occlusion), which are used as they are. Decides which material slots it can fill.");
      if (Widgets::Combo("Color Space", colorSpace, colorSpaces)) {
         m_EditedTextureSettings.colorSpace = static_cast<ColorSpace>(colorSpace);
      }
      Widgets::SetNextRowTooltip("Make smaller copies of the image for drawing it at a distance, so that it does not shimmer. A DDS file's own are kept either way.");
      Widgets::Checkbox("Mipmaps", m_EditedTextureSettings.isMipmapped);
      static constexpr std::array<const char*, 4> compressions = {"Automatic", "None", "Standard (BC7)", "Normal Map (BC5)"};
      int compression = static_cast<int>(m_EditedTextureSettings.compression);
      Widgets::SetNextRowTooltip("How the texture is compressed, to a quarter of its size. Automatic uses Normal Map for a normal map named as one, and Standard for anything else. Normal Map keeps only red and green. None is exact, for gradients and lookup tables. An image whose size is not a multiple of 4 each way is never compressed.");
      if (Widgets::Combo("Compression", compression, compressions)) {
         m_EditedTextureSettings.compression = static_cast<TextureCompression>(compression);
      }
   }
   if (DrawApplyButtons(source)) {
      m_EditedTextureSettings = source.textureSettings;
   }
}


// Changed settings are applied (saved to the .meta file, then reimported with) or reverted.
// Unchanged, the source can be reimported with the settings it has. Only one or the other is
// offered, so that there is no reimporting that quietly ignores changes not yet applied.
bool
AssetBrowserPanel::DrawApplyButtons(const AssetSource& source) {
   ImGui::Spacing();
   if (!HasUnappliedSettings()) {
      if (ImGui::Button(PKZL_ICON_ARROWS_COUNTER_CLOCKWISE " Reimport")) {
         m_ReimportRequest = source.id;
      }
      ImGui::SetItemTooltip("Import the source again with its saved settings.");
      return false;
   }
   const bool isBeingCompiled = IsBeingCompiled(source);
   {
      const ScopedDisabled disabled(isBeingCompiled);
      if (ImGui::Button(PKZL_ICON_CHECK " Apply & Reimport")) {
         m_IsApplyRequested = true;
      }
   }
   ImGui::SetItemTooltip(isBeingCompiled ? "The source is being compiled. Its settings can be applied once that is done." : "Save these settings to the source's .meta file, and reimport it with them.");
   ImGui::SameLine();
   const bool isReverted = ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert");
   ImGui::SetItemTooltip("Go back to the saved settings.");
   ImGui::SameLine();
   const ScopedColor color(ImGuiCol_Text, Theme::Warning);
   ImGui::TextUnformatted("Not applied");
   return isReverted;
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
AssetBrowserPanel::DrawDeleteConfirmation() {
   constexpr const char* popupName = "Delete?";
   if (!m_DeletePath.empty() && !ImGui::IsPopupOpen(popupName)) {
      ImGui::OpenPopup(popupName);
   }
   if (!ImGui::BeginPopupModal(popupName, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      return;
   }
   const std::filesystem::path absolute = m_Database.GetAssetsDirectory() / m_DeletePath;
   std::error_code error;
   const bool isFolder = std::filesystem::is_directory(absolute, error);
   ImGui::Text("Delete %s '%s'?", isFolder ? "the folder" : "", Filesystem::ToUtf8(m_DeletePath.filename()).c_str());
   {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      if (isFolder) {
         ImGui::TextUnformatted("Everything in it is deleted too.");
      } else if (AssetDatabase::IsSourceFile(m_DeletePath)) {
         ImGui::TextUnformatted("Its .meta file is deleted with it. Scenes and assets that use what it compiles to will no longer find it.");
      }
      ImGui::TextUnformatted(IsTrashRecoverable ? "It goes to the Recycle Bin, from where it can be restored." : "This cannot be undone.");
   }
   ImGui::Spacing();
   if (ImGui::Button(PKZL_ICON_TRASH " Delete")) {
      Delete(m_DeletePath);
      m_DeletePath.clear();
      ImGui::CloseCurrentPopup();
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      m_DeletePath.clear();
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndPopup();
}


std::optional<std::string>
AssetBrowserPanel::GetChangeBlocker(const std::filesystem::path& path) const {
   if (path.empty()) {
      return "The Assets folder itself cannot be renamed or deleted.";
   }
   if (m_Database.IsCompiling()) {
      return "Assets are being compiled, which reads their files. Files can be renamed and deleted once that is done.";
   }
   return std::nullopt;
}


void
AssetBrowserPanel::StartRename(const std::filesystem::path& path) {
   std::error_code error;
   const bool isFolder = std::filesystem::is_directory(m_Database.GetAssetsDirectory() / path, error);
   m_RenamePath = path;
   // A file's extension decides what it is, so only the name before it is edited.
   m_RenameText = Filesystem::ToUtf8(isFolder ? path.filename() : path.stem());
   m_IsRenameFocusRequested = true;
   m_Selection = {.path = path};
}


// A source keeps its .meta file, renamed with it: the .meta holds its id, which every reference
// to its assets uses, so the rename changes nothing for them. A folder's files keep theirs by
// moving with the folder.
void
AssetBrowserPanel::CommitRename() {
   const std::filesystem::path from = std::exchange(m_RenamePath, {});
   if (from.empty()) {
      return;
   }
   std::string name = m_RenameText;
   while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) {
      name.pop_back();
   }
   while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) {
      name.erase(name.begin());
   }
   if (name.empty() || name == "." || name == ".." || std::ranges::any_of(name, [](const char c) {
          return s_InvalidFileNameCharacters.contains(c) || static_cast<unsigned char>(c) < 32;
       })) {
      m_Toasts.Show(std::format("Cannot rename '{}' to '{}': a name cannot be empty or hold any of {}", Filesystem::ToUtf8(from.filename()), name, s_InvalidFileNameCharacters), ToastKind::Error);
      return;
   }
   if (const std::optional<std::string> blocker = GetChangeBlocker(from)) {
      m_Toasts.Show(std::format("Cannot rename '{}': {}", Filesystem::ToUtf8(from.filename()), *blocker), ToastKind::Error);
      return;
   }

   const std::filesystem::path& assets = m_Database.GetAssetsDirectory();
   std::error_code error;
   const bool isFolder = std::filesystem::is_directory(assets / from, error);
   std::filesystem::path to = from.parent_path() / Filesystem::FromUtf8(name);
   if (!isFolder) {
      to += from.extension();
   }
   if (to == from) {
      return;
   }
   // Differing only in case is a rename of the same file on Windows, where both names exist.
   if (std::filesystem::exists(assets / to, error) && !std::filesystem::equivalent(assets / from, assets / to, error)) {
      m_Toasts.Show(std::format("Cannot rename '{}' to '{}': something of that name is already there", Filesystem::ToUtf8(from.filename()), Filesystem::ToUtf8(to.filename())), ToastKind::Error);
      return;
   }

   std::filesystem::rename(assets / from, assets / to, error);
   if (error) {
      m_Toasts.Show(std::format("Cannot rename '{}': {}", Filesystem::ToUtf8(from), error.message()), ToastKind::Error);
      return;
   }
   const std::filesystem::path fromMeta = GetMetaPath(assets / from);
   if (!isFolder && std::filesystem::exists(fromMeta, error)) {
      std::filesystem::rename(fromMeta, GetMetaPath(assets / to), error);
      if (error) {
         // Without its .meta the source would get a new id, and lose every reference to it, so
         // the rename is undone.
         m_Toasts.Show(std::format("Cannot rename the .meta file of '{}', so it keeps its name: {}", Filesystem::ToUtf8(from), error.message()), ToastKind::Error);
         std::error_code undoError;
         std::filesystem::rename(assets / to, assets / from, undoError);
         return;
      }
   }
   PKZL_LOG_INFO("Renamed '{}' to '{}'", Filesystem::ToUtf8(from.generic_u8string()), Filesystem::ToUtf8(to.generic_u8string()));

   if (const std::optional<std::filesystem::path> selected = Reparent(m_Selection.path, from, to)) {
      m_Selection.path = *selected;
   }
   if (const std::optional<std::filesystem::path> folder = Reparent(m_Location.folder, from, to)) {
      m_Location.folder = *folder;
   }
   m_Callbacks.onRenamed(assets / from, assets / to);
   m_IsRefreshRequested = true;
   m_IsScanRequested = true;
}


void
AssetBrowserPanel::Delete(const std::filesystem::path& path) {
   if (const std::optional<std::string> blocker = GetChangeBlocker(path)) {
      m_Toasts.Show(std::format("Cannot delete '{}': {}", Filesystem::ToUtf8(path.filename()), *blocker), ToastKind::Error);
      return;
   }
   const std::filesystem::path absolute = m_Database.GetAssetsDirectory() / path;
   try {
      std::error_code error;
      const bool isFolder = std::filesystem::is_directory(absolute, error);
      MoveToTrash(absolute);
      if (const std::filesystem::path meta = GetMetaPath(absolute); !isFolder && std::filesystem::exists(meta, error)) {
         MoveToTrash(meta);
      }
      PKZL_LOG_INFO("Deleted '{}'", Filesystem::ToUtf8(path.generic_u8string()));
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
   if (Reparent(m_Selection.path, path, path)) {
      m_Selection = {};
   }
   if (Reparent(m_Location.folder, path, path)) {
      SetLocation({.folder = path.parent_path()});
   }
   m_IsRefreshRequested = true;
   m_IsScanRequested = true;
}


std::filesystem::path
AssetBrowserPanel::MakeUniquePath(const std::filesystem::path& folder, const std::string_view stem, const std::string_view extension) const {
   const std::string fileName = MakeFileName(stem);
   std::filesystem::path path = folder / Filesystem::FromUtf8(std::format("{}{}", fileName, extension));
   std::error_code error;
   for (int number = 2; std::filesystem::exists(m_Database.GetAssetsDirectory() / path, error); ++number) {
      path = folder / Filesystem::FromUtf8(std::format("{} {}{}", fileName, number, extension));
   }
   return path;
}


// A folder is not a source, so it is renamed straight away rather than once the database has
// found it.
void
AssetBrowserPanel::CreateFolder(const std::filesystem::path& folder) {
   const std::filesystem::path path = MakeUniquePath(folder, "New Folder", "");
   std::error_code error;
   std::filesystem::create_directory(m_Database.GetAssetsDirectory() / path, error);
   if (error) {
      m_Toasts.Show(std::format("Cannot create the folder '{}': {}", Filesystem::ToUtf8(path), error.message()), ToastKind::Error);
      return;
   }
   ScanFolder();
   SetLocation({.folder = folder});
   StartRename(path);
}


void
AssetBrowserPanel::CreateMaterial(const std::filesystem::path& folder, const std::string_view name, const MaterialAsset& material, const bool isOpenWanted) {
   const std::filesystem::path path = MakeUniquePath(folder, name, MaterialFileExtension);
   try {
      SaveMaterialSource(m_Database.GetAssetsDirectory() / path, material);
      m_CreatedFile = CreatedFile{.path = path, .isRenameWanted = !isOpenWanted, .isOpenWanted = isOpenWanted};
      m_IsRefreshRequested = true;
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
}


void
AssetBrowserPanel::CreateGraph(const std::filesystem::path& folder, const NewGraphKind& kind) {
   const std::filesystem::path path = MakeUniquePath(folder, std::format("New {}", kind.label), GraphFileExtension);
   try {
      SaveGraph(Graph(std::string(kind.kind)), m_GraphNodes, m_Database.GetAssetsDirectory() / path);
      m_CreatedFile = CreatedFile{.path = path, .isRenameWanted = true};
      m_IsRefreshRequested = true;
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
}


void
AssetBrowserPanel::CreateMask(const std::filesystem::path& folder, const std::string_view name, const AssetId skeleton, const bool isOpenWanted) {
   const std::filesystem::path path = MakeUniquePath(folder, name, BoneMaskFileExtension);
   try {
      SaveBoneMaskSource(m_Database.GetAssetsDirectory() / path, {.skeleton = skeleton});
      m_CreatedFile = CreatedFile{.path = path, .isRenameWanted = !isOpenWanted, .isOpenWanted = isOpenWanted};
      m_IsRefreshRequested = true;
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
}


// A prefab is a scene with exactly one root (see Scene/Prefab.h), so the smallest is one empty
// entity. It is named after the file as made: renaming the file later leaves the entity's name,
// which is what instances are called, to be changed in the prefab editor.
void
AssetBrowserPanel::CreatePrefab(const std::filesystem::path& folder) {
   const std::filesystem::path path = MakeUniquePath(folder, "New Prefab", PrefabFileExtension);
   try {
      Scene prefab;
      prefab.CreateEntity(Filesystem::ToUtf8(path.stem()));
      SaveScene(prefab, m_Components, m_Database.GetAssetsDirectory() / path);
      m_CreatedFile = CreatedFile{.path = path, .isRenameWanted = true};
      m_IsRefreshRequested = true;
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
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
   const std::filesystem::path path = MakeUniquePath(source.path.parent_path(), std::format("{} Ragdoll", skeleton.name), RagdollFileExtension);
   try {
      SaveRagdollSource(m_Database.GetAssetsDirectory() / path, ragdoll);
      m_CreatedFile = CreatedFile{.path = path, .isOpenWanted = true};
      m_IsRefreshRequested = true;
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
}

}
