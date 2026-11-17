#pragma once

#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/GameplaySystem.h"
#include "Pikzel/Scripting/ScriptInterop.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// C# scripts on entities: the Script component, and the gameplay system that runs the scripts it
// names (see docs/Scripting.md).
namespace Pikzel {

class ComponentRegistry;
class InputMap;
class Scene;
class ScriptHost;

// Attaches a C# script to an entity: an instance of the named class, a subclass of Pikzel.Script
// in the game's script assembly, is created for the entity while the game plays.
//
// An entity has at most one Script, as it has at most one of any component. Behaviour made of
// several scripts goes on child entities, one script each, or into one script that does both.
// That keeps the component a plain value like every other, saved and edited the same way, and
// an entity's script found without a search; several scripts per entity would need a list
// component with its own identity for each entry, for little gain while the scene hierarchy
// already groups behaviour (see "One script per entity" in docs/Scripting.md).
struct Script {
   // The class's full name, namespace included: "Sandbox.Spinner". Empty for none.
   std::string ClassName;
};

// Registers Script with the registry.
void RegisterScriptComponents(ComponentRegistry& registry);

// What the script system did in the last frame, and in all, for tests and tools.
struct ScriptStatistics {
   // Calls into managed code to run scripts, since the system was made. One per frame at most.
   uint64_t managedCallCount = 0;
   // In the last frame that ran scripts.
   uint32_t createdCount = 0;
   uint32_t updatedCount = 0;
   uint32_t destroyedCount = 0;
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
// which calls OnDestroy, then OnCreate, then OnUpdate (see "Batching" in docs/Scripting.md for
// why one call rather than one per entity). Reset, as play stops or the scene is replaced,
// destroys every instance, while the scene they ran in is still there.
//
// Each Reset starts a new session. Script handles carry the session they were made in (see
// NativeApi in ScriptInterop.h), so an Entity a script kept from an earlier play is stale, even
// if an entity now has the same handle.
//
// The host must outlive the system. One system runs scripts per host: the managed instance table
// is the host's, keyed by entity handle, so two worlds sharing a host would mix up their entities.
class ScriptSystem final : public GameplaySystem {
public:
   explicit ScriptSystem(ScriptHost& host);
   ~ScriptSystem() override;

   ScriptSystem(const ScriptSystem&) = delete;
   ScriptSystem& operator=(const ScriptSystem&) = delete;

   void Update(GameplayContext& context) override;
   void Reset() override;

   const ScriptStatistics& GetStatistics() const;

private:
   // Sends the frame's lists to the managed side, if there is anything in them.
   void RunScripts(float deltaTime);

   ScriptHost& m_Host;

   // The scene and actions of the last Update: what Reset runs OnDestroy against. A World's scene
   // and input map are the same objects for its whole life, and it resets its systems before it
   // replaces the scene's contents.
   Scene* m_Scene = nullptr;
   const InputMap* m_Actions = nullptr;

   // The entities that have an instance on the managed side, and the class it was created as.
   std::unordered_map<Entity, std::string> m_Instances;
   uint32_t m_Session = 1;
   float m_ElapsedTime = 0.0f;
   std::unordered_set<uint64_t> m_ReportedStaleHandles;

   // This frame's lists, kept to reuse their memory.
   std::vector<uint64_t> m_Destroyed;
   std::vector<ScriptCreate> m_Created;
   std::vector<uint64_t> m_Updated;

   ScriptStatistics m_Statistics;
};

}
