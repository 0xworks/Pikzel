#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/ModelSplitter.h"
#include "PikzelEd/Panels/Panel.h"

#include <filesystem>
#include <functional>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Pikzel {

class AssetDatabase;
struct AssetSource;
struct CompileResult;

// The type of an asset being dragged from the asset browser. The payload is its AssetId.
inline constexpr const char* AssetPayloadType = "PKZL_ASSET";

// Call between BeginDragDropTarget and EndDragDropTarget. Returns the id of an asset of the
// given type dropped on the target, once the mouse is released. Other assets are not
// accepted.
std::optional<AssetId> AcceptAssetDrop(const AssetDatabase& database, AssetType type);

// Shows the project's source assets, and the assets compiled from them.
//
// The left side is a tree of the Assets folder: folders, then source files, each of which
// opens to list the assets it produced (its model, meshes, materials and textures, or its
// environment). A source that is waiting to be compiled, or failed to, says so. A model, or
// the source that produced it, can be dragged into the viewport or the hierarchy to add it
// to the scene, and an environment onto an Environment component's panorama (see
// AcceptAssetDrop).
//
// The right side shows the selected source: its path, its state, why it failed if it did, and
// its import settings, if it has any, which can be changed and applied. Applying writes the source's .meta
// file and compiles it again, and the renderer then reloads whatever changed.
//
// The panel changes the database (compiling, saving settings), but what follows a compile,
// reloading the changed assets, involves the asset manager and the renderer, which the panel
// knows nothing about. It reports each compile to onCompiled, which the editor gives it.
//
// The tree also lists the graph files (.pkgraph) in the Assets folder. They are not sources:
// nothing compiles them yet, so the database does not know them, and the panel finds them
// itself (see RefreshGraphFiles). Double-clicking one reports it to onOpenGraph.
class AssetBrowserPanel final : public Panel {
public:
   using CompileCallback = std::function<void(const CompileResult&)>;
   using OpenGraphCallback = std::function<void(const std::filesystem::path&)>;

   // A folder in the tree. Defined with the panel's implementation.
   struct Folder;

   // A joint offered as the root motion joint, and how deep it is in its skeleton.
   struct JointChoice {
      std::string name;
      uint32_t depth = 0;
   };

   AssetBrowserPanel(AssetDatabase& database, CompileCallback onCompiled, OpenGraphCallback onOpenGraph);

   // Looks for graph files in the Assets folder again. The panel does so when it is created and
   // when Refresh is pressed; the editor calls it when the database is refreshed for other
   // reasons, and after a graph is saved.
   void RefreshGraphFiles();

protected:
   void OnImGui(EditorContext& context) override;

private:
   void DrawFolder(const Folder& folder);
   void DrawSource(const AssetSource& source);
   void DrawGraphFile(const std::filesystem::path& path);
   void DrawDetails();
   void DrawClipSettings(const AssetSource& source);
   // Reads the joints of the source's skeletons into m_Joints, unless they are already there.
   void LoadJoints(const AssetSource& source);

   AssetDatabase& m_Database;
   CompileCallback m_OnCompiled;
   OpenGraphCallback m_OnOpenGraph;
   // The graph files in the Assets folder, relative to it, in path order.
   std::vector<std::filesystem::path> m_GraphFiles;

   // The selected source, by id, which survives the database refreshing its list.
   AssetId m_SelectedSource;
   // The selected source's import settings as being edited, and which source they were
   // taken from. They are only written to the source when applied.
   ModelImportSettings m_EditedSettings;
   AssetId m_EditedSettingsSource;
   // The joints of the selected source's skeletons, read from their compiled files, and which
   // source they are of. Read again when the selection changes or something is compiled.
   std::vector<JointChoice> m_Joints;
   AssetId m_JointsSource;

   // What was asked for while drawing, done once the panel has been drawn (see OnImGui).
   bool m_IsRefreshRequested = false;
   bool m_IsApplyRequested = false;
   std::optional<AssetId> m_ReimportRequest;
};

}
