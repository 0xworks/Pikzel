#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelAssetPipeline/ModelSplitter.h"
#include "PikzelEd/AssetThumbnails.h"
#include "PikzelEd/Panels/GraphPanel.h"
#include "PikzelEd/Panels/Panel.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Pikzel {

class AssetDatabase;
class AssetManager;
class CommandList;
class ComponentRegistry;
class GraphicsDevice;
class ImGuiRenderer;
class NodeRegistry;
class Toasts;
struct AssetInfo;
struct AssetSource;

// Shows the project's Assets folder, and the assets compiled from it, in three panes.
//
//  - Folders, on the left: the folder hierarchy. A model file (glTF or FBX) is shown in it as a
//    folder too, since it holds many assets (its model, meshes, materials, textures, skeletons
//    and clips), even though on disk it is one file.
//  - Content, in the middle: what the folder (or model file) chosen on the left holds, as tiles
//    with a thumbnail where one can be made (see AssetThumbnails) and an icon otherwise.
//    Double-clicking a folder or a model file goes into it; double-clicking anything else opens
//    it in its editor. Right-clicking makes new things (folders, materials, animation graphs,
//    bone masks) and renames and deletes those that are files of their own.
//  - Details, on the right: a selected source's import settings, which live in its .meta file
//    (an asset compiled from a model shows only which file it came from). Only models have any
//    so far: their scale, lights, clip sample rate, root motion, and
//    the settings of each clip. Things that are content, edited for what they are rather than
//    for how they are imported (graphs, bone masks, materials, ragdolls, clips), are never edited
//    here, but in an editor of their own, reached through the callbacks.
//
//    Settings are edited on a copy, one source's at a time, until they are applied. Selecting
//    something that has none keeps the copy; selecting another source with settings needs it, so
//    the panel first asks whether to apply or discard edits not applied, as the asset editors do
//    (see AssetEditorPanel). The editor asks about them too before it closes.
//
// Files on disk and the database
// ------------------------------
// The panes are drawn from the database's list of sources (see AssetDatabase), with what it
// does not list added from the folder itself: folders, empty ones included, and scene files,
// which are not sources. Those are read from disk now and then (see ScanFolder) rather than every
// frame.
//
// The panel changes files: it creates them, renames them with their .meta files (which hold
// their ids, so that every reference to them survives the rename), and deletes them, to the
// Recycle Bin where there is one (see Trash.h). It never changes the database itself. After
// changing files it asks the editor, through onRefresh, to look at the folder again, and the
// database finds what changed. A file the panel has just created is selected once the database
// lists it, which may be a few frames later if a compile is under way. While a compile is under
// way, nothing is renamed or deleted, since the compile is reading the files.
//
// Settings are saved to the database, but compiling is the editor's (see "Compiling assets" in
// Editor.h): the panel asks for it through onCompile.
class AssetBrowserPanel final : public Panel {
public:
   struct Callbacks {
      // Look for changed sources and compile them.
      std::function<void()> onRefresh;
      // Compile these sources, changed or not.
      std::function<void(std::span<const AssetId>)> onCompile;
      // Open things in their editors. Paths are absolute.
      std::function<void(const std::filesystem::path&)> onOpenGraph;
      std::function<void(const std::filesystem::path&)> onOpenScene;
      std::function<void(AssetId)> onOpenClip;
      std::function<void(AssetId)> onOpenMaterial;
      std::function<void(AssetId)> onOpenRagdoll;
      std::function<void(AssetId)> onOpenBoneMask;
      // Meshes, models, skeletons, textures and environments, which have nothing to edit, are
      // opened in the asset viewer to be looked at.
      std::function<void(AssetId, AssetType)> onOpenAsset;
      // A file or folder was renamed (or moved). Paths are absolute. For whatever holds a path
      // rather than an id: open graphs, the scene being edited, the project's startup scene.
      std::function<void(const std::filesystem::path& from, const std::filesystem::path& to)> onRenamed;
   };

   // A joint offered as the root motion joint, and how deep it is in its skeleton.
   struct JointChoice {
      std::string name;
      uint32_t depth = 0;
   };

   // A folder of the folder pane. Defined with the panel's implementation.
   struct FolderNode;
   // A tile of the content pane. Defined with the panel's implementation.
   struct Item;

   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight). graphNodes and
   // graphKinds are for making new graphs, as the graph panel makes them, and components for
   // writing new prefabs, which are scenes. What fails is shown in toasts.
   AssetBrowserPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, AssetDatabase& database, const NodeRegistry& graphNodes, std::span<const NewGraphKind> graphKinds, const ComponentRegistry& components, uint32_t framesInFlight, Toasts& toasts, Callbacks callbacks);
   ~AssetBrowserPanel() override;

   // Forgets what was read from compiled files, and the thumbnails, after a compile changed
   // them. Call AssetManager::Invalidate first.
   void InvalidateAssets(std::span<const AssetId> ids) override;

   // Records making the next thumbnail asked for (see AssetThumbnails::Render).
   void Render(CommandList& commandList, uint32_t inFlightIndex) override;

   // Whether a source's import settings have been edited and not applied. False once its file is
   // no longer in the project, as there is then nothing to apply them to.
   bool HasUnappliedSettings() const;
   // The file name of the source whose settings are being edited, for asking about them.
   std::string GetEditedSettingsName() const;
   // Saves the edited settings and has the source reimported with them. Returns whether nothing is
   // left unapplied. If they cannot be saved, they are kept, and a toast says why. Not to be called
   // while the panel is being drawn.
   bool ApplySettings();

protected:
   void OnImGui(EditorContext& context) override;

private:
   // Where the content pane is looking: a folder, by its path relative to the Assets folder
   // (empty for the Assets folder itself), or into a model file, by its source id.
   struct Location {
      std::filesystem::path folder;
      AssetId model;

      bool operator==(const Location&) const = default;
   };

   // What is selected in the content pane. A file or folder by its path relative to the Assets
   // folder, which survives the database refreshing its list; a compiled asset by its id.
   struct Selection {
      std::filesystem::path path;
      AssetId asset;

      bool operator==(const Selection&) const = default;
      bool IsEmpty() const;
   };

   // A file the panel has just created, to select once the database lists it, and then either
   // rename (as a new folder, material, graph or mask is, for its name to be typed straight away)
   // or open in its editor.
   struct CreatedFile {
      std::filesystem::path path;
      bool isRenameWanted = false;
      bool isOpenWanted = false;
   };

   // Reads the folders and scene files of the Assets folder.
   void ScanFolder();
   FolderNode BuildFolderTree() const;
   void SetLocation(Location location);

   void DrawToolbar();
   void DrawBreadcrumbs();
   void DrawFolderPane(const FolderNode& root);
   void DrawFolderNode(const FolderNode& node);
   void DrawContentPane(const FolderNode& root);
   std::vector<Item> GatherItems(const FolderNode& root) const;
   void DrawItem(const Item& item, float tileWidth, float thumbnailSize);
   void DrawItemMenu(const Item& item);
   void DrawNewMenu(const std::filesystem::path& folder);
   void DrawDetailsPane();
   // Lists the scenes that use any of assets, each a link that selects it.
   void DrawUsedBy(std::span<const AssetInfo> assets);
   void DrawDeleteConfirmation();
   void OpenItem(const Item& item);
   void HandleContentKeys(const std::vector<Item>& items);

   // A model or image file's import settings.
   //
   // Has the edited copy be source's, and returns true, unless it holds edits to another source
   // that are not applied: then it asks about those, and there is nothing to show yet.
   bool StartEditingSettings(const AssetSource& source);
   // Goes back to the source whose settings are being edited.
   void SelectEditedSource();
   void DrawUnappliedSettingsPopup();
   void DrawModelSettings(const AssetSource& source);
   void DrawClipSettings(const AssetSource& source);
   void DrawTextureSettings(const AssetSource& source);
   // Apply & Reimport and Revert for changed settings, or Reimport for unchanged ones. Returns
   // whether Revert was clicked.
   bool DrawApplyButtons(const AssetSource& source);
   // Reads the joints of the source's skeletons into m_Joints, unless they are already there.
   void LoadJoints(const AssetSource& source);

   // Renaming and deleting. Paths are relative to the Assets folder.
   void StartRename(const std::filesystem::path& path);
   void CommitRename();
   void Delete(const std::filesystem::path& path);
   // Why the file or folder cannot be renamed or deleted now, or nothing if it can.
   std::optional<std::string> GetChangeBlocker(const std::filesystem::path& path) const;

   // Making new files, in folder (relative to the Assets folder), named name, or name followed by
   // a number if that is taken.
   void CreateFolder(const std::filesystem::path& folder);
   void CreateMaterial(const std::filesystem::path& folder, std::string_view name, const MaterialAsset& material, bool isOpenWanted);
   void CreateGraph(const std::filesystem::path& folder, const NewGraphKind& kind);
   void CreateMask(const std::filesystem::path& folder, std::string_view name, AssetId skeleton, bool isOpenWanted);
   // A prefab of one empty root entity, named after the file.
   void CreatePrefab(const std::filesystem::path& folder);
   // Starts a ragdoll for the skeleton, fitted to every mesh skinned to it, beside the model, and
   // opens it in the ragdoll editor.
   void CreateRagdoll(const AssetSource& source, const AssetInfo& skeleton);
   // A path in folder, relative to the Assets folder, for a new file named stem with extension,
   // with a number after the stem if that is taken.
   std::filesystem::path MakeUniquePath(const std::filesystem::path& folder, std::string_view stem, std::string_view extension) const;

   bool IsBeingCompiled(const AssetSource& source) const;

   AssetDatabase& m_Database;
   const NodeRegistry& m_GraphNodes;
   const ComponentRegistry& m_Components;
   std::span<const NewGraphKind> m_GraphKinds;
   Toasts& m_Toasts;
   Callbacks m_Callbacks;
   AssetThumbnails m_Thumbnails;

   // The folders of the Assets folder, relative to it, sorted, and when they were last read.
   std::vector<std::filesystem::path> m_Folders;
   std::chrono::steady_clock::time_point m_LastScanTime;

   Location m_Location;
   // Set when the location changes, so that the folder pane opens the folders down to it.
   bool m_IsLocationRevealRequested = true;
   Selection m_Selection;
   // What is typed into the search box: only items whose names contain it are shown.
   std::string m_Search;
   // The size of a tile's thumbnail, in logical pixels.
   float m_ThumbnailSize = 80.0f;

   // The file or folder being renamed, and the name being typed. Empty when nothing is.
   std::filesystem::path m_RenamePath;
   std::string m_RenameText;
   bool m_IsRenameFocusRequested = false;
   // The file or folder waiting for its deletion to be confirmed.
   std::filesystem::path m_DeletePath;

   // The selected model's or image's import settings as being edited, and which source they
   // were taken from. They are only written to the source when applied.
   ModelImportSettings m_EditedSettings;
   TextureImportSettings m_EditedTextureSettings;
   AssetId m_EditedSettingsSource;
   // The settings as they were taken, to tell edits made here from a .meta file changed elsewhere.
   ModelImportSettings m_OriginalSettings;
   TextureImportSettings m_OriginalTextureSettings;
   // Whether to open the popup asking about edits not applied, and whether it has been opened and
   // not yet answered.
   bool m_IsSettingsPopupRequested = false;
   bool m_IsSettingsPopupOpen = false;
   // The joints of the selected model's skeletons, and which source they are of.
   std::vector<JointChoice> m_Joints;
   AssetId m_JointsSource;

   std::optional<CreatedFile> m_CreatedFile;

   // What was asked for while drawing, done once the panel has been drawn (see OnImGui).
   bool m_IsRefreshRequested = false;
   bool m_IsScanRequested = false;
   bool m_IsApplyRequested = false;
   std::optional<AssetId> m_ReimportRequest;
};

}
