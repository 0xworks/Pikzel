#include "Pikzel/Scripting/ScriptSystem.h"

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Physics/PhysicsEvents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/GameplaySystem.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scripting/ScriptApi.h"
#include "Pikzel/Scripting/ScriptHost.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <expected>
#include <limits>
#include <optional>
#include <stdexcept>

namespace Pikzel {

namespace {

int32_t
ToCount(const size_t count) {
   PKZL_CORE_ASSERT(count <= static_cast<size_t>(std::numeric_limits<int32_t>::max()), "too many scripts for one batch");
   return static_cast<int32_t>(count);
}


ScriptVector3
ToScriptVector3(const rtm::vector4f vector) {
   return {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)};
}


ScriptPhysicsEventKind
ToSensorKind(const TouchPhase phase) {
   return phase == TouchPhase::Begin ? ScriptPhysicsEventKind::SensorEnter : ScriptPhysicsEventKind::SensorExit;
}


ScriptPhysicsEventKind
ToContactKind(const TouchPhase phase) {
   return phase == TouchPhase::Begin ? ScriptPhysicsEventKind::ContactBegin : ScriptPhysicsEventKind::ContactEnd;
}


// A Script's field values are one JSON object to reflection, so the entities they refer to (an
// Entity field, or a physics view of one) are found here instead, for copying and for checking
// a loaded scene (see EntityReferences.h). The text is rewritten only when a reference changes,
// so visiting only to read leaves it as it was.
void
VisitScriptEntityReferences(Script& script, const EntityReferenceVisitor& visit) {
   const std::optional<std::vector<ScriptFieldEntry>> entries = ReadScriptFields(script.Fields);
   if (!entries) {
      return;
   }
   for (const ScriptFieldEntry& entry : *entries) {
      if (!entry.value || !IsScriptEntityType(entry.value->type)) {
         continue;
      }
      ScriptFieldValue value = *entry.value;
      bool isChanged = false;
      const auto visitId = [&](ScriptValue& item) {
         Id& id = std::get<Id>(item);
         if (id.Value == 0) {
            return;
         }
         const Id original = id;
         visit(id);
         isChanged |= id != original;
      };
      if (value.isList) {
         std::ranges::for_each(value.items, visitId);
      } else {
         visitId(value.value);
      }
      if (isChanged) {
         script.Fields = SetScriptField(script.Fields, entry.name, value);
      }
   }
}


// The assets a Script's asset fields name (prefabs, fonts, textures, scenes, audio clips, materials),
// for the scene's dependencies (see AssetReferences.h), so that tools can tell what a scene's scripts use.
void
VisitScriptAssetReferences(const Script& script, const AssetReferenceVisitor& visit) {
   const std::optional<std::vector<ScriptFieldEntry>> entries = ReadScriptFields(script.Fields);
   if (!entries) {
      return;
   }
   for (const ScriptFieldEntry& entry : *entries) {
      if (!entry.value || !IsScriptAssetFieldType(entry.value->type)) {
         continue;
      }
      if (entry.value->isList) {
         for (const ScriptValue& item : entry.value->items) {
            visit(std::get<Guid>(item));
         }
      } else {
         visit(std::get<Guid>(entry.value->value));
      }
   }
}


// Adds the materials that a Script's fields name to materials.
void
AddScriptMaterials(const Script& script, std::vector<AssetId>& materials) {
   const std::optional<std::vector<ScriptFieldEntry>> entries = ReadScriptFields(script.Fields);
   if (!entries) {
      return;
   }
   const auto add = [&](const ScriptValue& value) {
      if (const AssetId id = std::get<Guid>(value); !id.IsNull()) {
         materials.push_back(id);
      }
   };
   for (const ScriptFieldEntry& entry : *entries) {
      if (!entry.value || entry.value->type != ScriptFieldType::Material) {
         continue;
      }
      if (entry.value->isList) {
         std::ranges::for_each(entry.value->items, add);
      } else {
         add(entry.value->value);
      }
   }
}

}


void
RegisterScriptComponents(ComponentRegistry& registry) {
   registry.Register<Script>("Script")
      .Field<&Script::ClassName>("className", {.label = "Class", .hint = FieldHint::ScriptClass})
      .JsonObjectField<&Script::Fields>("fields")
      .EntityReferences<&VisitScriptEntityReferences>()
      .AssetReferences<&VisitScriptAssetReferences>();
}


std::vector<AssetId>
ListScriptMaterials(const Scene& scene) {
   std::vector<AssetId> materials;
   scene.Each<const Script>([&](Entity, const Script& script) {
      AddScriptMaterials(script, materials);
   });
   return materials;
}


ScriptSystem::ScriptSystem(ScriptHost& host, const ComponentRegistry& components, AssetManager& assets)
: m_Host(host)
, m_Registry(components)
, m_Prefabs(assets, components) {
   std::expected<std::vector<ScriptComponentBinding>, std::string> bindings = ResolveScriptComponents(components, host.GetComponentTable());
   if (!bindings) {
      throw std::runtime_error(bindings.error());
   }
   m_Components = std::move(*bindings);
}


ScriptSystem::~ScriptSystem() {
   Reset();
}


void
ScriptSystem::Update(GameplayContext& context) {
   PKZL_PROFILE_FUNCTION();
   m_Scene = &context.scene;
   m_Actions = &context.actions;
   m_Physics = &context.physics;
   m_Cameras = &context.cameras;
   m_Ragdolls = &context.ragdolls;
   m_Animation = &context.animation;
   m_Audio = &context.audio;
   m_Ui = &context.ui;
   m_TimeScale = &context.timeScale;
   m_IsQuitRequested = &context.isQuitRequested;
   m_IsFullscreen = &context.isFullscreen;
   m_RenderQuality = &context.renderQuality;
   m_RequestedScene = &context.requestedScene;
   m_ElapsedTime += context.deltaTime;

   m_Destroyed.clear();
   m_Created.clear();
   m_CreatedFields.clear();
   m_CreatedMaterials.clear();
   m_Updated.clear();
   // Lines last until scripts next run, so they stay on screen while the game is paused.
   m_DebugLines.lines.clear();

   // Instances whose entity, or Script, has gone, or now names another class.
   Scene& scene = context.scene;
   std::erase_if(m_Instances, [&](const auto& instance) {
      const auto& [entity, className] = instance;
      const Script* script = scene.IsValid(entity) ? scene.TryGet<Script>(entity) : nullptr;
      if (script && script->ClassName == className) {
         return false;
      }
      m_Destroyed.push_back(ToScriptHandle(entity, m_Session));
      return true;
   });

   // New instances, and the update list. The class names are passed as views of the strings in
   // m_Instances, whose elements stay put until they are erased, which nothing does during the
   // call. The fields are copied, and pointed at once every copy is made, as m_CreatedFields
   // moves its strings while it grows.
   scene.Each<const Script>([&](const Entity entity, const Script& script) {
      if (script.ClassName.empty()) {
         return;
      }
      const uint64_t handle = ToScriptHandle(entity, m_Session);
      const auto [instance, isNew] = m_Instances.try_emplace(entity, script.ClassName);
      if (isNew) {
         const std::string& className = instance->second;
         m_Created.push_back({.entity = handle, .className = className.data(), .classNameLength = ToCount(className.size())});
         m_CreatedFields.push_back(script.Fields);
         AddScriptMaterials(script, m_CreatedMaterials);
      }
      m_Updated.push_back(handle);
   });
   for (size_t i = 0; i < m_Created.size(); ++i) {
      m_Created[i].fields = m_CreatedFields[i].data();
      m_Created[i].fieldsLength = ToCount(m_CreatedFields[i].size());
   }

   RunScripts(&context);
}


// The frame's animation and physics events, turned into calls on scripts, in one batch. The
// events are read here, in LateUpdate, right after the animation and physics steps that produced
// them, so a script reacts to a footstep or a collision in the frame it happened, before the
// frame is drawn: a collected pickup is gone, and a respawned player is at the start, in the
// frame they touched.
//
// Animation events come first, in the scene's order of Animators, then physics events, in the
// physics world's order within each kind of event, and the kinds in turn: sensor events, then
// contacts, then hits, then joint breaks (see "Physics events" in docs/Scripting.md). Each
// physics event is told to the first entity's script, then the second's.
void
ScriptSystem::LateUpdate(GameplayContext& context) {
   PKZL_PROFILE_FUNCTION();
   m_AnimationEvents.clear();
   m_PhysicsEvents.clear();
   m_EventText.clear();
   m_Statistics.animationEventCount = 0;
   m_Statistics.physicsEventCount = 0;
   if (m_Instances.empty() || m_Scene == nullptr) {
      return;
   }

   AddAnimationEvents(context.scene);

   const PhysicsEvents& events = context.physics.GetEvents();
   const auto tell = [&](const Entity receiver, const Entity other, ScriptPhysicsEvent event) {
      AddPhysicsEvent(ToScriptHandle(receiver, m_Session), receiver, other, event);
   };
   for (const SensorEvent& event : events.sensors) {
      const ScriptPhysicsEventKind kind = ToSensorKind(event.phase);
      tell(event.sensor, event.visitor, {.other = ToScriptHandle(event.visitor, m_Session), .kind = kind});
      tell(event.visitor, event.sensor, {.other = ToScriptHandle(event.sensor, m_Session), .kind = kind});
   }
   for (const ContactEvent& event : events.contacts) {
      const ScriptPhysicsEventKind kind = ToContactKind(event.phase);
      tell(event.entityA, event.entityB, {.other = ToScriptHandle(event.entityB, m_Session), .kind = kind});
      tell(event.entityB, event.entityA, {.other = ToScriptHandle(event.entityA, m_Session), .kind = kind});
   }
   for (const HitEvent& event : events.hits) {
      // The normal points from A towards B. Each script is given it pointing towards the other.
      const ScriptVector3 point = ToScriptVector3(event.point);
      const ScriptVector3 normal = ToScriptVector3(event.normal);
      const ScriptVector3 reversed = {-normal.x, -normal.y, -normal.z};
      tell(event.entityA, event.entityB, {.other = ToScriptHandle(event.entityB, m_Session), .point = point, .normal = normal, .approachSpeed = event.approachSpeed, .kind = ScriptPhysicsEventKind::ContactHit});
      tell(event.entityB, event.entityA, {.other = ToScriptHandle(event.entityA, m_Session), .point = point, .normal = reversed, .approachSpeed = event.approachSpeed, .kind = ScriptPhysicsEventKind::ContactHit});
   }
   for (const JointBreakEvent& event : events.jointBreaks) {
      const ScriptPhysicsEvent jointBreak{.joint = ToScriptHandle(event.entity, m_Session), .kind = ScriptPhysicsEventKind::JointBreak, .jointType = static_cast<ScriptJointType>(event.type)};
      ScriptPhysicsEvent toEntity = jointBreak;
      toEntity.other = ToScriptHandle(event.connectedBody, m_Session);
      tell(event.entity, event.connectedBody, toEntity);
      if (!event.connectedBody.IsNull()) {
         ScriptPhysicsEvent toConnected = jointBreak;
         toConnected.other = jointBreak.joint;
         tell(event.connectedBody, event.entity, toConnected);
      }
   }
   // One call even with no events: it also runs every script's OnLateUpdate.
   ScriptContext scriptContext = MakeContext();
   const ScriptEvents delivery{
      .context = &scriptContext,
      .animationEvents = m_AnimationEvents.data(),
      .physicsEvents = m_PhysicsEvents.data(),
      .text = m_EventText.data(),
      .animationEventCount = ToCount(m_AnimationEvents.size()),
      .physicsEventCount = ToCount(m_PhysicsEvents.size()),
      .textLength = ToCount(m_EventText.size()),
      .deltaTime = context.deltaTime,
   };
   if (!m_Host.DeliverEvents(delivery)) {
      PKZL_CORE_LOG_ERROR("Delivering events and late updates to scripts failed (see the exception above)");
   }
   ++m_Statistics.managedCallCount;
   m_Statistics.animationEventCount = static_cast<uint32_t>(m_AnimationEvents.size());
   m_Statistics.physicsEventCount = static_cast<uint32_t>(m_PhysicsEvents.size());
   DestroyPending();
}


// The names are copied into one buffer, rather than pointed at in the Animators, so that the call
// does not depend on the Animators staying put while handlers run: a handler may remove an
// Animator, or add a component that moves every Animator in the scene's storage.
void
ScriptSystem::AddAnimationEvents(const Scene& scene) {
   scene.Each<const Animator>([&](const Entity entity, const Animator& animator) {
      if (animator.Events.empty() || !m_Instances.contains(entity)) {
         return;
      }
      const uint64_t receiver = ToScriptHandle(entity, m_Session);
      for (const AnimationEvent& event : animator.Events) {
         m_AnimationEvents.push_back({
            .receiver = receiver,
            .clip = {.high = event.clip.High, .low = event.clip.Low},
            .nameOffset = ToCount(m_EventText.size()),
            .nameLength = ToCount(event.name.size()),
            .kind = static_cast<ScriptAnimationEventKind>(event.kind),
            .timeInState = event.timeInState,
         });
         m_EventText += event.name;
      }
   });
}


void
ScriptSystem::AddPhysicsEvent(const uint64_t receiverHandle, const Entity receiver, const Entity other, ScriptPhysicsEvent event) {
   // An event goes only to an entity with a script instance, and only while both entities live:
   // an event about an entity destroyed since the physics step (by a C++ system, or a script) is
   // stale, and a script must never be handed an Entity that is already gone. The same check also
   // drops the ends physics reports, a step late, for entities destroyed in earlier frames.
   const Scene& scene = *m_Scene;
   if (!m_Instances.contains(receiver) || !scene.IsValid(receiver) || (!other.IsNull() && !scene.IsValid(other))) {
      return;
   }
   event.receiver = receiverHandle;
   m_PhysicsEvents.push_back(event);
}


void
ScriptSystem::Reset() {
   if (!m_Instances.empty() && m_Scene && m_Actions && m_Physics) {
      m_Destroyed.clear();
      m_Created.clear();
      m_Updated.clear();
      for (const auto& [entity, className] : m_Instances) {
         m_Destroyed.push_back(ToScriptHandle(entity, m_Session));
      }
      RunScripts(nullptr);
   }
   m_Instances.clear();
   m_ReportedStaleHandles.clear();
   m_ReportedMissingComponents.clear();
   m_PendingDestroys.clear();
   // After OnDestroy, which may draw: nothing scripts drew should outlive play.
   m_DebugLines = {};
   m_Prefabs.Clear();
   m_ElapsedTime = 0.0f;
   m_CreatedMaterials.clear();
   // Session 0 is never used, so that no live entity's script handle is ever 0, the null handle.
   m_Session = m_Session == std::numeric_limits<uint32_t>::max() ? 1 : m_Session + 1;
}


std::span<const DebugLine>
ScriptSystem::GetDebugLines() const {
   return m_DebugLines.lines;
}


std::span<const AssetId>
ScriptSystem::GetCreatedMaterials() const {
   return m_CreatedMaterials;
}


const ScriptStatistics&
ScriptSystem::GetStatistics() const {
   return m_Statistics;
}


std::optional<ScriptLoadResult>
ScriptSystem::ReloadScripts(const std::filesystem::path& path) {
   PKZL_PROFILE_FUNCTION();
   if (m_Instances.empty() || m_Scene == nullptr) {
      return m_Host.LoadGameAssembly(path, nullptr, {});
   }

   // Every instance this system has asked for, in the order the entities were created, so that
   // OnAfterReload runs in a predictable order. Entities whose Script has gone since the last
   // frame are included: they get their instance back, and the next Update destroys it properly,
   // with OnDestroy.
   std::vector<std::pair<Entity, const std::string*>> instances;
   instances.reserve(m_Instances.size());
   for (const auto& [entity, className] : m_Instances) {
      instances.emplace_back(entity, &className);
   }
   std::ranges::sort(instances, {}, [](const auto& instance) {
      return instance.first.GetHandle();
   });
   // An instance the reload makes new, rather than carrying over (its class was missing, or it
   // had been disabled), gets the fields of its Script, as at any creation.
   m_Created.clear();
   m_CreatedFields.clear();
   for (const auto& [entity, className] : instances) {
      const Script* script = m_Scene->IsValid(entity) ? m_Scene->TryGet<Script>(entity) : nullptr;
      m_Created.push_back({.entity = ToScriptHandle(entity, m_Session), .className = className->data(), .classNameLength = ToCount(className->size())});
      m_CreatedFields.push_back(script && script->ClassName == *className ? script->Fields : std::string());
   }
   for (size_t i = 0; i < m_Created.size(); ++i) {
      m_Created[i].fields = m_CreatedFields[i].data();
      m_Created[i].fieldsLength = ToCount(m_CreatedFields[i].size());
   }

   ScriptContext context = MakeContext();
   std::optional<ScriptLoadResult> result = m_Host.LoadGameAssembly(path, &context, m_Created);
   ++m_Statistics.managedCallCount;
   m_Created.clear();
   m_CreatedFields.clear();
   DestroyPending();
   return result;
}


std::optional<std::string>
ScriptSystem::GetScriptFields(const Entity entity) {
   if (m_Scene == nullptr || !m_Instances.contains(entity)) {
      return std::nullopt;
   }
   ScriptContext context = MakeContext();
   ++m_Statistics.managedCallCount;
   return m_Host.GetScriptFields(context, ToScriptHandle(entity, m_Session));
}


bool
ScriptSystem::SetScriptField(const Entity entity, const std::string_view name, const ScriptFieldValue& value) {
   if (m_Scene == nullptr || !m_Instances.contains(entity)) {
      return false;
   }
   ScriptContext context = MakeContext();
   ++m_Statistics.managedCallCount;
   return m_Host.SetScriptField(context, ToScriptHandle(entity, m_Session), name, WriteScriptFieldValue(value));
}


void
ScriptSystem::RunScripts(const GameplayContext* gameplay) {
   if (m_Destroyed.empty() && m_Created.empty() && m_Updated.empty()) {
      return;
   }

   ScriptContext context = MakeContext();
   ScriptUpdate update{
      .context = &context,
      .destroyed = m_Destroyed.data(),
      .created = m_Created.data(),
      .updated = m_Updated.data(),
      .destroyedCount = ToCount(m_Destroyed.size()),
      .createdCount = ToCount(m_Created.size()),
      .updatedCount = ToCount(m_Updated.size()),
      .elapsedTime = m_ElapsedTime,
      .timeScale = m_TimeScale ? *m_TimeScale : 1.0f,
   };
   if (gameplay) {
      update.deltaTime = gameplay->deltaTime;
      update.unscaledDeltaTime = gameplay->unscaledDeltaTime;
      update.fixedDeltaTime = gameplay->fixedDeltaTime;
      update.fixedStepCount = gameplay->fixedStepCount;
      update.fixedStepFraction = gameplay->fixedStepFraction;
   }
   if (!m_Host.UpdateScripts(update)) {
      PKZL_CORE_LOG_ERROR("Running scripts failed (see the exception above)");
   }

   ++m_Statistics.managedCallCount;
   m_Statistics.createdCount = static_cast<uint32_t>(m_Created.size());
   m_Statistics.updatedCount = static_cast<uint32_t>(m_Updated.size());
   m_Statistics.destroyedCount = static_cast<uint32_t>(m_Destroyed.size());
   m_Statistics.fixedStepCount = update.fixedStepCount;
   DestroyPending();
}


ScriptContext
ScriptSystem::MakeContext() {
   return ScriptContext{
      .scene = *m_Scene,
      .actions = *m_Actions,
      .physics = *m_Physics,
      .cameras = *m_Cameras,
      .session = m_Session,
      .reportedStaleHandles = m_ReportedStaleHandles,
      .reportedMissingComponents = m_ReportedMissingComponents,
      .pendingDestroys = m_PendingDestroys,
      .queryResults = m_QueryResults,
      .components = m_Components,
      .ragdolls = m_Ragdolls,
      .debugLines = &m_DebugLines,
      .animation = m_Animation,
      .timeScale = m_TimeScale,
      .isQuitRequested = m_IsQuitRequested,
      .isFullscreen = m_IsFullscreen,
      .renderQuality = m_RenderQuality,
      .requestedScene = m_RequestedScene,
      .audio = m_Audio,
      .prefabs = &m_Prefabs,
      .registry = &m_Registry,
      .ui = m_Ui,
   };
}


void
ScriptSystem::DestroyPending() {
   // An entity may already be gone: destroyed with an ancestor that was destroyed before it.
   for (const Entity entity : m_PendingDestroys) {
      if (m_Scene->IsValid(entity)) {
         m_Scene->DestroyEntity(entity);
      }
   }
   m_PendingDestroys.clear();
}

}
