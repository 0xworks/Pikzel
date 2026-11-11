#pragma once

#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorCamera.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/ViewportGrid.h"
#include "PikzelImGui/ImGuiRenderer.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Pikzel {

class AssetDatabase;
class AssetManager;
class CommandList;
class GraphicsDevice;
class SceneRenderer;
struct Animator;
struct CompileResult;
struct SceneView;

// Plays one clip on its character, away from the scene being edited, with the controls for
// looking at it closely: playing forwards and backwards, scrubbing, stepping a frame at a time,
// and authoring the clip's events. Double-clicking a clip in the asset browser opens it here.
//
// The preview is a scene of its own
// ---------------------------------
// The viewer builds a private Scene holding the model the clip was imported with (the only
// model it can play on: a clip is made for its model's skeleton), a sun and a sky, and plays
// the clip with an AnimationSystem of its own. Nothing here touches the scene being edited, so
// the clip can be paused, scrubbed and stepped without disturbing the characters there, and
// without anything to undo.
//
// It renders that scene with a SceneRenderer of its own, too. A SceneRenderer keeps per-frame
// state (its frame constants, the frame's skinned vertices, its shadow maps), so it can render
// only one view of one scene per frame. A second renderer is the simplest way to show a second
// scene. It costs a second copy of the previewed model's GPU resources and of the shadow maps,
// which an editor can afford. Teaching the renderer to draw several views a frame would avoid
// that, and will be worth doing once something more than a preview needs it. The renderer is
// made the first time a clip is opened, so a viewer never used costs nothing.
//
// Events
// ------
// Clip events are authored in the import settings of the model the clip came from (glTF and
// FBX cannot carry them), as times in seconds. The viewer edits a copy of the clip's events:
// they are drawn on the timeline as they are edited, and saved to the model's .meta file and
// compiled in only when applied, as the asset browser applies its settings. Applying reports
// the compile to onCompiled, for the editor to reload what changed.
class ClipViewerPanel final : public Panel {
public:
   using CompileCallback = std::function<void(const CompileResult&)>;

   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight).
   ClipViewerPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, AssetDatabase& database, uint32_t framesInFlight, CompileCallback onCompiled);
   ~ClipViewerPanel() override;

   // Shows the clip, playing on its model, and opens the panel.
   void Open(AssetId clip);

   // Advances the preview by deltaTime seconds. Call once a frame, before Render.
   void Update(float deltaTime);

   // Records rendering the preview into the panel's image, if the panel was drawn this frame.
   void Render(CommandList& commandList, uint32_t inFlightIndex);

   // Forgets loaded copies of assets that were recompiled, and rebuilds the preview if its model
   // or clip was among them. Call AssetManager::Invalidate first.
   void InvalidateAssets(std::span<const AssetId> ids);

protected:
   void OnImGui(EditorContext& context) override;

private:
   // Builds the preview scene for m_Clip: its model, with the clip on the model's Animator.
   void BuildPreview();
   void DrawToolbar(const Clip& clip);
   void DrawPreview(float height);
   void DrawTimeline(const Clip& clip);
   void DrawEvents(const Clip& clip);
   void HandleShortcuts(const Clip& clip);
   // Keeps the edited events in step with the model's saved settings, which another panel, or
   // an earlier apply, may have changed.
   void SyncEvents();
   void ApplyEvents();
   void PauseAtFrame(const Clip& clip, int64_t frame);
   void Play(float direction);
   void Resize(uint32_t width, uint32_t height);
   SceneView GetSceneView() const;
   // The Animator playing the clip in the preview, if the preview has been built.
   Animator* FindAnimator();
   const ClipAsset* FindClipAsset();

   GraphicsDevice& m_Device;
   AssetManager& m_Assets;
   AssetDatabase& m_Database;
   CompileCallback m_OnCompiled;
   uint32_t m_FramesInFlight = 0;

   AssetId m_Clip;
   // The clip's name, which keys its settings in the model's import settings, and its source.
   std::string m_ClipName;
   AssetId m_Source;
   // The model the preview was built from, to rebuild it when the model is recompiled.
   AssetId m_Model;
   // Why there is no preview, when there is not.
   std::string m_Problem;

   Scene m_Scene;
   AnimationSystem m_Animation;
   std::unique_ptr<SceneRenderer> m_Renderer;
   // The entity whose Animator plays the clip.
   Entity m_Character;
   // Whether the camera should be fitted to the preview once its meshes are on the GPU.
   bool m_IsFramingRequested = false;

   Texture m_ColorTexture;
   Texture m_DepthTexture;
   ImGuiImage m_Image;
   ViewportGrid m_Grid;
   bool m_AreTexturesNew = true;
   bool m_IsImagePlaced = false;
   EditorCamera m_Camera;
   float m_NearDistance = 0.01f;
   float m_Ev100 = 15.0f;
   bool m_IsGridVisible = true;
   bool m_IsSkeletonViewEnabled = false;

   // The clip's events as being edited, and as last saved, to tell whether there is anything
   // to apply.
   std::vector<ClipEvent> m_EditedEvents;
   std::vector<ClipEvent> m_SavedEvents;
   // The event selected in the list, or dragged on the timeline.
   std::optional<std::size_t> m_SelectedEvent;
   std::optional<std::size_t> m_DraggedEvent;
   bool m_IsApplyRequested = false;
   // The name of the last event the clip passed while playing.
   std::string m_LastEvent;
};

}
