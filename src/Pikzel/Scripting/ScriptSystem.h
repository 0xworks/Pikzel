#pragma once

#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Renderer/DebugLine.h"
#include "Pikzel/Scene/GameplaySystem.h"
#include "Pikzel/Scene/PrefabLibrary.h"
#include "Pikzel/Scripting/ScriptApi.h"
#include "Pikzel/Scripting/ScriptComponents.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptInterop.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// C# scripts on entities: the Script component, and the gameplay system that runs the scripts it
// names (see docs/Scripting.md).
namespace Pikzel {

class AnimationSystem;
class AssetManager;
class AudioSystem;
class CameraSystem;
class ComponentRegistry;
class InputMap;
class PhysicsWorld;
class RagdollSystem;
class Scene;
class ScriptHost;
class UiContext;

// Attaches a C# script to an entity: an instance of the named class, a subclass of Pikzel.Script
// in the game's script assembly, is created for the entity while the game plays.
//
// An entity has at most one Script, as it has at most one of any component. Behaviour made of
// several scripts goes on child entities, one script each, or into one script that does both.
// That keeps the component a plain value like every other, saved and edited the same way, and
// an entity's script found without a search; several scripts per entity would need a list
// component with its own identity for each entry, for little gain while the scene hierarchy
// already groups behaviour (see "One script per entity" in docs/Scripting.md).
//
// Fields holds the values chosen in the editor for the class's exposed fields (public ones, and
// those marked [SerializeField]), and only those that differ from the class's defaults: a JSON
// object, by field name, in the format of Scripting/ScriptFields.h. A field not in it takes
// whatever the class's constructor gives it, so changing a default in the code changes it for
// every entity that has not chosen its own. Each instance gets these values after its
// constructor, before OnCreate. A value for a field the class no longer has, or now has with
// another type, is kept, and has no effect, until it is removed in the editor (see "Script
// fields" in docs/Scripting.md).
struct Script {
   // The class's full name, namespace included: "Sandbox.Spinner". Empty for none.
   std::string ClassName;
   // The fields' values that differ from the class's defaults, as JSON text; empty for none.
   std::string Fields;
};

// Registers Script with the registry.
void RegisterScriptComponents(ComponentRegistry& registry);

// The materials that the fields of the scene's scripts name, for whoever shows the scene to load
// before it starts (see "Materials" below).
std::vector<AssetId> ListScriptMaterials(const Scene& scene);

// What the script system did in the last frame, and in all, for tests and tools.
struct ScriptStatistics {
   // Calls into managed code, since the system was made: at most two a frame, one to run the
   // scripts and one to deliver animation and physics events, each made only if there is
   // something to do.
   uint64_t managedCallCount = 0;
   // In the last frame that ran scripts.
   uint32_t createdCount = 0;
   uint32_t updatedCount = 0;
   uint32_t destroyedCount = 0;
   // The fixed steps the scripts were given in the last frame that ran them (see "Fixed steps"
   // below).
   int32_t fixedStepCount = 0;
   // Animation events delivered to scripts in the last frame (see ScriptAnimationEvent).
   uint32_t animationEventCount = 0;
   // Physics events delivered to scripts in the last frame, one per script told (see
   // ScriptPhysicsEvent).
   uint32_t physicsEventCount = 0;
};

// Runs the C# scripts of every entity with a Script component, as a gameplay system (see
// Scene/GameplaySystem.h), so scripts run only while the world simulates: in play mode, never
// while an editor edits the scene.
//
// Script instances live on the managed side, in a table keyed by entity handle. This system
// keeps only which entities it has asked to have one, and of which class, and each frame works
// out the differences:
//
//  - destroyed: entities that have gone, or lost their Script, or whose ClassName changed;
//  - created: entities with a Script (and a ClassName) that have no instance yet;
//  - updated: every entity with an instance, in the scene's order.
//
// It then hands all three lists to the managed side in one call (ScriptHost::UpdateScripts),
// which calls OnDestroy, then OnCreate, then OnFixedUpdate, then OnUpdate (see "Batching" in
// docs/Scripting.md for why one call rather than one per entity). Reset, as play stops or the
// scene is replaced, destroys every instance, while the scene they ran in is still there.
//
// Fixed steps
// -----------
// The world says how many fixed steps are due each frame (see "The fixed step" in
// Scene/World.h). The system passes the count along with the lists, and the managed side takes
// the steps in the same call: for each step, OnFixedUpdate on every instance, in the update
// list's order, so that every script has taken step n before any takes step n + 1, as their
// simulations may read one another. Then OnUpdate, once. A frame with no step due calls no
// OnFixedUpdate at all; one with two calls each script's twice.
//
// Animation and physics events
// ----------------------------
// In LateUpdate, after the frame's animation and physics steps, the system turns what they
// reported into calls on scripts, and hands them all to the managed side in a second call
// (ScriptHost::DeliverEvents).
//
// Animation events come first, as animation ran first: the clip events, and states entered and
// exited, that each Animator's update passed (Animator::Events), for the script on the Animator's
// own entity, in the scene's order of Animators and each Animator's order of events. The
// Animator's entity is the character, which is where a script that reacts to its animation (a
// footstep's sound, a weapon released) belongs.
//
// Then physics events (see Physics/PhysicsEvents.h). An event goes to the script of each entity
// it is about: a sensor event to the sensor's and the visitor's, a contact or hit to both
// entities', a joint break to the joint's entity's and the connected entity's. One whose other
// entity has been destroyed is dropped, as is one for an entity with no instance. See "Animation
// events" and "Physics events" in docs/Scripting.md for the order, and why the events are
// delivered when they are.
//
// Entities a script destroys (Entity.Destroy) go once the call they were destroyed in returns,
// so that nothing disappears from under a batch half way through.
//
// Prefabs
// -------
// Scripts spawn entities by instantiating prefabs (Pikzel.Prefab). The system loads each prefab
// through the asset manager the first time a script instantiates it, waits for it, reads it into
// a Scene, and keeps it for the rest of the play (see PrefabLibrary), so the second bullet costs
// only the copy. Reset lets them go, so that a prefab compiled again between plays is loaded
// afresh. The instance is made at once, and is whole when Instantiate returns, so the script can
// set its velocity or parent it straight away; its own scripts start next frame, with the other
// new instances, as scripts added any other way do.
//
// Each Reset starts a new session. Script handles carry the session they were made in (see
// NativeApi in ScriptInterop.h), so an Entity a script kept from an earlier play is stale, even
// if an entity now has the same handle.
//
// Debug lines
// -----------
// Scripts draw lines over the scene through Pikzel.DebugDraw. The system keeps them from the
// start of one frame's scripts to the start of the next, so a script redraws what it wants seen
// every frame, and lines drawn in a physics event handler, which runs in LateUpdate, are kept
// with those of OnUpdate. Nothing keeps a line for longer: a line that outlived the frame would
// need a lifetime, and a way to be told apart from this frame's, for little gain over drawing it
// again. While the game is paused, scripts do not run, so the last frame's lines stay on screen.
// The system only collects them; drawing them is up to whoever shows the scene (see
// GetDebugLines).
//
// Materials
// ---------
// A script changes what a mesh is drawn with by swapping one material for another
// (MeshInstance.SetMaterial). The renderer does not draw a mesh until all its materials are on the
// GPU, so swapping in one that has never been drawn would make the mesh vanish for a few frames.
// The materials a script may swap in are known beforehand, from its fields, so whoever shows the
// scene has the renderer load them early (SceneRenderer::RequestMaterials): those of a scene's
// scripts with the scene (ListScriptMaterials), and those of scripts spawned later in the frame
// each starts (GetCreatedMaterials). The system only says which they are, and knows no renderer.
//
// Hot reload
// ----------
// ReloadScripts loads a rebuilt game assembly in place of the running one, between frames. The
// managed side saves each instance's fields, drops the old assembly, and recreates every instance
// this system has asked for from the new classes, with OnBeforeReload and OnAfterReload rather
// than OnDestroy and OnCreate (see "Hot reload" in docs/Scripting.md). The session does not
// change, so script handles, and the entities scripts hold, stay valid. This system's own record
// of instances is unchanged too: an entity whose class the new assembly lacks keeps its entry and
// gets no calls, and is recreated by a later reload that brings the class back.
//
// Components
// ----------
// Scripts reach components through wrappers generated from a ComponentRegistry, which pass the
// engine indices into a table of components (see ScriptComponents.h). The system resolves that
// table against the registry it is given, once, when it is made, and throws if the wrappers were
// generated from components that differ from the registry's: scripts would otherwise read and
// write the wrong fields. A component the registry lacks is left out, and no entity has it.
//
// The host, the registry and the asset manager must outlive the system. One system runs scripts per host: the
// managed instance table is the host's, keyed by entity handle, so two worlds sharing a host would
// mix up their entities.
class ScriptSystem final : public GameplaySystem {
public:
   ScriptSystem(ScriptHost& host, const ComponentRegistry& components, AssetManager& assets);
   ~ScriptSystem() override;

   ScriptSystem(const ScriptSystem&) = delete;
   ScriptSystem& operator=(const ScriptSystem&) = delete;

   void Update(GameplayContext& context) override;
   void LateUpdate(GameplayContext& context) override;
   void Reset() override;

   const ScriptStatistics& GetStatistics() const;

   // The lines scripts drew in the last frame they ran (see "Debug lines" above), for a viewport
   // to pass to the renderer (SceneView::debugLines). Valid until the next Update or Reset.
   std::span<const DebugLine> GetDebugLines() const;

   // The materials that the fields of the scripts started in the last frame they ran name (see
   // "Materials" above). Valid until the next Update or Reset.
   std::span<const AssetId> GetCreatedMaterials() const;

   // Loads the game assembly at path in place of the running one, recreating every script
   // instance from it (see "Hot reload" above). Call it between frames, outside World::Update.
   // Works in edit mode too, when there are no instances. Returns nothing, with the reason logged,
   // if the new assembly cannot be loaded, in which case the old one carries on.
   std::optional<ScriptLoadResult> ReloadScripts(const std::filesystem::path& path);

   // Script fields while the game plays, for the editor (see "Script fields" in
   // docs/Scripting.md). Call these between frames, outside World::Update.

   // The current values of the exposed fields of the entity's script instance, as a JSON object
   // in the format of Scripting/ScriptFields.h, or nothing if it has no instance. One call into
   // managed code: an editor asks for the selected entity's, once a frame.
   std::optional<std::string> GetScriptFields(Entity entity);

   // Sets one exposed field of the entity's script instance, without any other call to it.
   // Returns whether the instance has the field, with value's type.
   bool SetScriptField(Entity entity, std::string_view name, const ScriptFieldValue& value);

private:
   // Sends the frame's lists to the managed side, if there is anything in them, with the clock of
   // context (or, from Reset, a clock that has not moved).
   void RunScripts(const GameplayContext* context);

   // Adds an event for each of the frame's animation events of every Animator whose entity has an
   // instance (see "Animation and physics events" above).
   void AddAnimationEvents(const Scene& scene);

   // Adds an event for receiver's script about other, if receiver has an instance, and other is
   // null or alive (see "Animation and physics events" above).
   void AddPhysicsEvent(uint64_t receiverHandle, Entity receiver, Entity other, ScriptPhysicsEvent event);

   // What the native API works against during a call into managed code.
   ScriptContext MakeContext();

   // Destroys the entities scripts destroyed during the last call into managed code.
   void DestroyPending();

   ScriptHost& m_Host;
   // The host's component table, resolved against the registry the system was made with.
   std::vector<ScriptComponentBinding> m_Components;
   // The registry itself, which prefab instances are copied with.
   const ComponentRegistry& m_Registry;
   // The prefabs scripts have instantiated during this play (see "Prefabs" above).
   PrefabLibrary m_Prefabs;

   // The scene and actions of the last Update: what Reset runs OnDestroy against. A World's scene
   // and input map are the same objects for its whole life, and it resets its systems before it
   // replaces the scene's contents.
   Scene* m_Scene = nullptr;
   const InputMap* m_Actions = nullptr;
   PhysicsWorld* m_Physics = nullptr;
   CameraSystem* m_Cameras = nullptr;
   RagdollSystem* m_Ragdolls = nullptr;
   AnimationSystem* m_Animation = nullptr;
   AudioSystem* m_Audio = nullptr;
   UiContext* m_Ui = nullptr;
   float* m_TimeScale = nullptr;
   bool* m_IsQuitRequested = nullptr;
   bool* m_IsFullscreen = nullptr;
   RenderQuality* m_RenderQuality = nullptr;
   AssetId* m_RequestedScene = nullptr;

   // The entities that have an instance on the managed side, and the class it was created as.
   std::unordered_map<Entity, std::string> m_Instances;
   uint32_t m_Session = 1;
   float m_ElapsedTime = 0.0f;
   std::unordered_set<uint64_t> m_ReportedStaleHandles;
   std::set<std::pair<uint64_t, int32_t>> m_ReportedMissingComponents;

   // This frame's lists, kept to reuse their memory.
   std::vector<uint64_t> m_Destroyed;
   std::vector<ScriptCreate> m_Created;
   // The Fields of the entities in m_Created, copied, for the call to point at.
   std::vector<std::string> m_CreatedFields;
   std::vector<AssetId> m_CreatedMaterials;
   std::vector<uint64_t> m_Updated;
   std::vector<ScriptAnimationEvent> m_AnimationEvents;
   std::vector<ScriptPhysicsEvent> m_PhysicsEvents;
   // The animation events' names, which they point into by offset.
   std::string m_EventText;
   std::vector<Entity> m_PendingDestroys;
   std::vector<Entity> m_QueryResults;
   ScriptDebugLines m_DebugLines;

   ScriptStatistics m_Statistics;
};

}
