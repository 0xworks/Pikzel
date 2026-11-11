#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/ModelSplitter.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelImGui/AssetDragDrop.h"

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
// Graph files (.pkgraph) are sources like any other, compiled into animation graph assets, but
// edited in the editor rather than in another program: double-clicking one reports it to
// onOpenGraph. Double-clicking a clip reports it to onOpenClip, for the clip viewer, which is
// also where a clip's events are edited.
class AssetBrowserPanel final : public Panel {
public:
   using CompileCallback = std::function<void(const CompileResult&)>;
   using OpenGraphCallback = std::function<void(const std::filesystem::path&)>;
   using OpenClipCallback = std::function<void(AssetId)>;

   // A folder in the tree. Defined with the panel's implementation.
   struct Folder;

   // A joint offered as the root motion joint, and how deep it is in its skeleton.
   struct JointChoice {
      std::string name;
      uint32_t depth = 0;
   };

   AssetBrowserPanel(AssetDatabase& database, CompileCallback onCompiled, OpenGraphCallback onOpenGraph, OpenClipCallback onOpenClip);

protected:
   void OnImGui(EditorContext& context) override;

private:
   void DrawFolder(const Folder& folder);
   void DrawSource(const AssetSource& source);
   void DrawDetails();
   void DrawClipSettings(const AssetSource& source);
   // Reads the joints of the source's skeletons into m_Joints, unless they are already there.
   void LoadJoints(const AssetSource& source);

   AssetDatabase& m_Database;
   CompileCallback m_OnCompiled;
   OpenGraphCallback m_OnOpenGraph;
   OpenClipCallback m_OnOpenClip;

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
