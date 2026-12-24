#pragma once

#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/ClipContacts.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorCamera.h"
#include "PikzelEd/HistoryControls.h"
#include "PikzelEd/SnapshotHistory.h"
#include "PikzelEd/Panels/AssetEditorPanel.h"
#include "PikzelEd/ViewportGrid.h"
#include "PikzelImGui/ImGuiRenderer.h"

#include <imgui.h>
#include <rtm/types.h>

#include <cstddef>
#include <cstdint>
#include <deque>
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
class JobPool;
class SceneRenderer;
class Toasts;
struct Animator;
struct SceneView;

// Plays one clip on its character, away from the scene being edited, with the controls for
// looking at it closely: playing forwards and backwards, scrubbing, stepping a frame at a time,
// and authoring the clip's events and warp windows. Double-clicking a clip in the asset browser
// opens it here.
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
// Events and warp windows
// -----------------------
// Clip events, and warp windows (stretches of the clip whose root motion gameplay may bend, see
// Animation/MotionWarping.h), are authored in the import settings of the model the clip came
// from (glTF and FBX cannot carry them), as times in seconds. Together they are the clip's
// markers. The viewer edits a copy of them: they are drawn on the timeline as they are edited,
// and saved to the model's .meta file and compiled in only when applied, as the asset browser
// applies its settings. They share one undo history (see SnapshotHistory and RecordEdit), which
// Ctrl+Z and Ctrl+Y step through while the panel has the focus, since an edit that moves an
// event and then a window is one sequence of work on one clip. Applying asks the editor,
// through onCompile, to compile the model, which it does in the background, reloading what
// changed once it is done. While the model is being compiled, its markers cannot be applied.
// Opening another clip with markers not applied asks what to do with them (see AssetEditorPanel).
//
// Contacts
// --------
// The Contacts list shows where the clip plants its hands and feet: when, for how long, where
// relative to the root, and how far each slides while it is down (see Animation/ClipContacts.h).
// They are measured from the clip rather than authored, so they are not markers, and nothing is
// saved: they are found again when the clip is reimported, or the joints or thresholds change.
// Selecting one shades its frames on the timeline, and Warp aims a warp window at it (see
// "Contacts" in Animation/MotionWarping.h): the window ends on the frame the joint lands, and its
// target is where the joint should land rather than where the root should be. The list can be copied as a Markdown table,
// the form a game's design notes record measurements in; the asset compiler's --contacts prints
// the same for every clip of a model at once.
//
// Root motion
// -----------
// A clip with root motion plays in place, and moves its character by the root track instead
// (see Animation/RootMotion.h). Applied to the preview, that would walk the character out of
// view. Not applied, the clip looks as if it were treading water. So the viewer keeps the
// character still and moves the ground instead: it adds up how far root motion would have
// taken the character (m_RootPlacement), and draws the grid moved the opposite way, by the
// inverse of that. The character stays in the middle of the view and the camera stays where it
// was put, while the grid slides and turns beneath it as if it were walking over it. A foot
// that slides against the grid while it should be planted is a flaw in the clip, or in its
// root motion settings, and easy to see.
//
// Root motion is counted when the clip plays, from the Animator's RootMotion, and also when
// its time is set directly, by scrubbing or stepping (which an Animator does not count as
// playback), so that stepping through a clip a frame at a time moves the ground with it.
//
// Points the root has passed through are left behind as a trail of breadcrumbs, kept where
// they were dropped on the ground, so they slide away with the grid, fading as they go. They
// are dropped at a steady rate, so their spacing shows the speed: close together where the
// character slows, spread out where it hurries.
class ClipViewerPanel final : public AssetEditorPanel {
public:
   // What the viewer authors on a clip: its events and warp windows, as in its import settings.
   struct Markers {
      std::vector<ClipEvent> events;
      std::vector<ClipWarpWindow> warpWindows;

      bool operator==(const Markers&) const = default;
   };

   // jobs is the pool the preview's character is posed on, which must outlive the panel.
   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight).
   ClipViewerPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, JobPool& jobs, AssetDatabase& database, uint32_t framesInFlight, Toasts& toasts, CompileCallback onCompile);
   ~ClipViewerPanel() override;

   // Shows the clip, playing on its model, and opens the panel. If another clip has markers not
   // applied, the panel asks about them first.
   void Open(AssetId clip);

   // Advances the preview by deltaTime seconds. Call once a frame, before Render.
   void Update(float deltaTime);

   // Records rendering the preview into the panel's image, if the panel was drawn this frame.
   void Render(CommandList& commandList, uint32_t inFlightIndex) override;

   // Forgets loaded copies of assets that were recompiled, and rebuilds the preview if its model
   // or clip was among them. Call AssetManager::Invalidate first.
   void InvalidateAssets(std::span<const AssetId> ids) override;

   bool HasUnappliedEdits() const override;
   const std::string& GetAssetName() const override;

protected:
   void OnImGui(EditorContext& context) override;
   void SaveEdits(const AssetSource& source) override;

private:
   // Shows clip in place of the one shown, dropping its edited markers.
   void Show(AssetId clip);
   // Builds the preview scene for m_Clip: its model, with the clip on the model's Animator.
   void BuildPreview();
   void DrawToolbar(const Clip& clip);
   void DrawPreview(const Clip& clip, float height);
   void DrawTimeline(const Clip& clip);
   // The buttons for adding markers and applying them, and the lists of events and windows.
   void DrawMarkers(const Clip& clip);
   void DrawEventTable(const Clip& clip);
   void DrawWarpWindowTable(const Clip& clip);
   void DrawContactTable(const Clip& clip);
   // Finds the clip's contacts again, if anything they depend on has changed.
   void UpdateContacts(const ClipAsset& clipAsset);
   // Aims the selected warp window, or a new one, at the contact of the joint named.
   void AimWarpWindow(const Clip& clip, const ClipContact& contact, const std::string& joint);
   void HandleShortcuts(const Clip& clip);
   // Keeps the edited markers in step with the model's saved settings, which another panel, or
   // an earlier apply, may have changed.
   void SyncMarkers();
   // Adds an event, or a warp window, at seconds, and selects it.
   void AddEvent(float seconds);
   void AddWarpWindow(const Clip& clip, float seconds);
   // Selecting an event deselects any window, and the other way round, and shows its list.
   void SelectEvent(std::size_t index);
   void SelectWarpWindow(std::size_t index);
   // Records the edited markers as an undo step, if they changed and no edit is under way.
   void RecordEdit();
   void Undo();
   void Redo();
   void OnHistoryAction(HistoryAction action);
   void ForgetMissingSelection();
   void PauseAtFrame(const Clip& clip, int64_t frame);
   void Play(float direction);
   void Resize(uint32_t width, uint32_t height);
   // Adds motion, root motion in the space of the character's skeleton (as Animator::RootMotion),
   // to m_RootPlacement.
   void MoveRoot(const rtm::vqvf& motion);
   // Forgets how far the character has moved, and its trail.
   void MirrorPreview();
   const std::string& FindUnpairedJoints();
   void ResetRootMotion();
   // Ages the trail by deltaTime seconds, drops a breadcrumb when one is due, and lets go of the
   // ones that have faded away.
   void UpdateTrail(float deltaTime);
   // Draws the trail over the preview's image, at position and of size, in screen pixels.
   void DrawTrail(const ImVec2& position, const ImVec2& size) const;
   // The point on the ground under the character's root, in world space as the preview shows it.
   rtm::vector4f GetRootPosition() const;
   SceneView GetSceneView() const;
   // The Animator playing the clip in the preview, if the preview has been built.
   Animator* FindAnimator();
   const ClipAsset* FindClipAsset();

   GraphicsDevice& m_Device;
   AssetManager& m_Assets;
   uint32_t m_FramesInFlight = 0;

   AssetId m_Clip;
   // The clip's name, which keys its settings in the import settings of the model it came from,
   // m_Source.
   std::string m_ClipName;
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
   // Shows the clip as a mirrored Play Clip plays it, left for right (see Animation/Mirror.h):
   // only the preview, as the clip's warp windows, contacts and events stay as authored.
   bool m_IsMirrored = false;
   std::vector<rtm::vqvf> m_MirroredPose;
   // The names of the clip's skeleton's joints that mirror onto themselves though named for a
   // side (Skeleton::FindUnpairedJoints), for the Mirror toggle's warning; found once per skeleton.
   AssetId m_UnpairedSkeleton;
   std::string m_UnpairedJoints;

   // Root motion, shown by moving the grid rather than the character (see the class comment).
   struct Breadcrumb {
      // In ground space: the grid's own space, which slides under the character.
      rtm::vector4f Position;
      // Seconds since it was dropped.
      float Age = 0.0f;
   };
   bool m_IsRootMotionVisible = true;
   // Where root motion has taken the character, from where it stood when the clip was opened:
   // the transform from the world, where the character stays, to the ground the grid is drawn
   // on, which the character has walked over.
   Transform m_RootPlacement;
   // The Animator's Time after the last update, to tell when it has been set directly since.
   float m_LastTime = 0.0f;
   // Oldest first.
   std::deque<Breadcrumb> m_Trail;
   float m_SinceLastBreadcrumb = 0.0f;

   // The clip's markers as being edited, and as last saved, to tell whether there is anything
   // to apply.
   Markers m_Edited;
   Markers m_Saved;
   // The edited markers' undo history (see SnapshotHistory), and the name of the step the next
   // RecordEdit records, if a button gave it one this frame.
   SnapshotHistory<Markers> m_History;
   std::string m_EditDescription;
   // The event, or warp window, selected in its list or on the timeline; at most one of them.
   std::optional<std::size_t> m_SelectedEvent;
   std::optional<std::size_t> m_SelectedWarpWindow;
   // The event dragged on the timeline.
   std::optional<std::size_t> m_DraggedEvent;
   // A warp window dragged on the timeline: by its start, its end, or the whole of it, held
   // offset seconds after its start.
   enum class WarpWindowPart : uint8_t {
      Start,
      End,
      Whole,
   };
   struct DraggedWarpWindow {
      std::size_t index = 0;
      WarpWindowPart part = WarpWindowPart::Whole;
      float offset = 0.0f;
   };
   std::optional<DraggedWarpWindow> m_DraggedWarpWindow;
   // Which list to bring to the front next frame, once something in it is selected elsewhere.
   enum class MarkerList : uint8_t {
      Events,
      WarpWindows,
   };
   std::optional<MarkerList> m_ShownList;
   bool m_IsApplyRequested = false;
   // The name of the last event the clip passed while playing.
   std::string m_LastEvent;

   // The clip's contacts (see "Contacts" above), found for m_ContactJoints of the skeleton
   // m_ContactSkeleton, which start as the likely ones when the skeleton changes.
   ContactSettings m_ContactSettings;
   AssetId m_ContactSkeleton;
   std::vector<uint16_t> m_ContactJoints;
   std::vector<ClipContact> m_Contacts;
   bool m_AreContactsStale = true;
   std::optional<std::size_t> m_SelectedContact;
};

}
