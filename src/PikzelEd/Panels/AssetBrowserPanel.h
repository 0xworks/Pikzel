#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/BoneMaskFile.h"
#include "Pikzel/Asset/ModelSplitter.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelImGui/AssetDragDrop.h"

#include <filesystem>
#include <functional>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Pikzel {

class AssetDatabase;
struct AssetInfo;
struct AssetSource;

// Shows the project's source assets, and the assets compiled from them.
//
// The left side is a tree of the Assets folder: folders, then source files, each of which
// opens to list the assets it produced (its model, meshes, materials and textures, or its
// environment). A source that is waiting to be compiled, or failed to, says so. A model, or
// the source that produced it, can be dragged into the viewport or the hierarchy to add it
// to the scene, and an environment onto a SkyLight component's panorama (see
// AcceptAssetDrop).
//
// The right side shows the selected source: its path, its state, why it failed if it did, and
// its import settings, if it has any, which can be changed and applied. Applying writes the source's .meta
// file and compiles it again, and the renderer then reloads whatever changed.
//
// The panel saves settings to the database, but compiling is the editor's: compiles run in the
// background, one at a time, and what follows one, reloading the changed assets, involves the
// asset manager and the renderer, which the panel knows nothing about. So it asks the editor,
// through onRefresh (look for changed sources and compile them) and onCompile (compile these
// sources), and shows how far a compile under way has got. A source being compiled says so, and
// its settings or mask cannot be applied until the compile is done.
//
// Graph files (.pkgraph) are sources like any other, compiled into animation graph assets, but
// edited in the editor rather than in another program: double-clicking one reports it to
// onOpenGraph. Double-clicking a clip reports it to onOpenClip, for the clip viewer, which is
// also where a clip's events are edited.
//
// Bone mask files (.pkmask) are edited here, in the details of the selected mask: a weight for
// each joint of the skeleton the mask is authored against, listed as a tree. A mask is started
// from a skeleton, with New Bone Mask on the skeleton's menu.
//
// Material files (.pkmat, see Asset/MaterialFile.h) are edited in the material editor (see
// MaterialEditorPanel): double-clicking one reports it to onOpenMaterial. A material is started
// with the New Material button (in the selected file's folder), or New Material on a folder's
// menu, or copied from a model's material with New Material From This on the material's menu,
// for when a model's material is to be changed: a model's materials are compiled from the
// model, and changing them means changing the model. A new material opens in the editor.
//
// Ragdoll files (.pkragdoll, see Asset/RagdollFile.h) are edited in the ragdoll editor (see
// RagdollEditorPanel): double-clicking one reports it to onOpenRagdoll. A ragdoll is started
// from a skeleton, with New Ragdoll on the skeleton's menu, which fits one to every mesh skinned
// to the skeleton, and opens it in the editor.
class AssetBrowserPanel final : public Panel {
public:
   using RefreshCallback = std::function<void()>;
   using CompileCallback = std::function<void(std::span<const AssetId>)>;
   using OpenGraphCallback = std::function<void(const std::filesystem::path&)>;
   using OpenClipCallback = std::function<void(AssetId)>;
   using OpenMaterialCallback = std::function<void(AssetId)>;
   using OpenRagdollCallback = std::function<void(AssetId)>;

   // A folder in the tree. Defined with the panel's implementation.
   struct Folder;

   // A joint offered as the root motion joint, and how deep it is in its skeleton.
   struct JointChoice {
      std::string name;
      uint32_t depth = 0;
   };

   // A joint of the skeleton a bone mask is edited against.
   struct MaskJoint {
      std::string name;
      uint32_t depth = 0;
      // The index of its parent among the mask's joints, or -1 for a root.
      int32_t parent = -1;
   };

   AssetBrowserPanel(AssetDatabase& database, RefreshCallback onRefresh, CompileCallback onCompile, OpenGraphCallback onOpenGraph, OpenClipCallback onOpenClip, OpenMaterialCallback onOpenMaterial, OpenRagdollCallback onOpenRagdoll);

   // Forgets what was read from compiled files, after a compile changed them.
   void InvalidateAssets(std::span<const AssetId> ids);

protected:
   void OnImGui(EditorContext& context) override;

private:
   // folderPath is the folder's path relative to the Assets folder.
   void DrawFolder(const Folder& folder, const std::filesystem::path& folderPath);
   void DrawSource(const AssetSource& source);
   void DrawDetails();
   void DrawClipSettings(const AssetSource& source);
   // Reads the joints of the source's skeletons into m_Joints, unless they are already there.
   void LoadJoints(const AssetSource& source);
   void DrawMaskDetails(const AssetSource& source);
   void DrawMaskWeights();
   // Reads the joints of the skeleton into m_MaskJoints, unless they are already there.
   void LoadMaskJoints(AssetId skeleton);
   // Starts a bone mask for the skeleton, in a new file beside the source it comes from, which
   // is selected once the database has found it.
   void CreateMask(const AssetSource& source, const AssetInfo& skeleton);
   // Starts a ragdoll for the skeleton, fitted to every mesh skinned to it, in a new file beside
   // the source it comes from, which is selected and opened in the ragdoll editor once the
   // database has found it.
   void CreateRagdoll(const AssetSource& source, const AssetInfo& skeleton);
   // Writes material to a new material file in folder (relative to the Assets folder), named
   // name, or name followed by a number if that is taken, which is selected and opened in the
   // material editor once the database has found it.
   void CreateMaterial(const std::filesystem::path& folder, std::string_view name, const MaterialAsset& material);
   // Whether the source is in the compile under way, and so must not be changed.
   bool IsBeingCompiled(const AssetSource& source) const;

   AssetDatabase& m_Database;
   RefreshCallback m_OnRefresh;
   CompileCallback m_OnCompile;
   OpenGraphCallback m_OnOpenGraph;
   OpenClipCallback m_OnOpenClip;
   OpenMaterialCallback m_OnOpenMaterial;
   OpenRagdollCallback m_OnOpenRagdoll;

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

   // The selected bone mask as being edited, and as saved, and which source they are of. The
   // edited copy is only saved when applied, as import settings are.
   BoneMaskSource m_EditedMask;
   BoneMaskSource m_SavedMask;
   AssetId m_EditedMaskSource;
   // Why the selected mask could not be read, if it could not.
   std::string m_MaskError;
   // The joints of the skeleton the mask is edited against, and which skeleton they are of.
   std::vector<MaskJoint> m_MaskJoints;
   AssetId m_MaskJointsSkeleton;

   // A source just created (a mask, a material or a ragdoll), to select once a refresh has found it, which
   // may be a few frames later if a compile is under way.
   std::optional<std::filesystem::path> m_CreatedSource;

   // What was asked for while drawing, done once the panel has been drawn (see OnImGui).
   bool m_IsRefreshRequested = false;
   bool m_IsApplyRequested = false;
   bool m_IsMaskSaveRequested = false;
   std::optional<AssetId> m_ReimportRequest;
};

}
