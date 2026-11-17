#include "Pikzel/Scripting/ScriptSystem.h"

#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scripting/ScriptApi.h"
#include "Pikzel/Scripting/ScriptHost.h"

#include <cassert>
#include <limits>

namespace Pikzel {

namespace {

int32_t ToCount(const size_t count) {
   assert(count <= static_cast<size_t>(std::numeric_limits<int32_t>::max()) && "too many scripts for one batch");
   return static_cast<int32_t>(count);
}

}


void RegisterScriptComponents(ComponentRegistry& registry) {
   registry.Register<Script>("Script")
      .Field<&Script::ClassName>("className", {.label = "Class", .hint = FieldHint::ScriptClass});
}


ScriptSystem::ScriptSystem(ScriptHost& host)
: m_Host(host) {}


ScriptSystem::~ScriptSystem() {
   Reset();
}


void ScriptSystem::Update(GameplayContext& context) {
   m_Scene = &context.scene;
   m_Actions = &context.actions;
   m_ElapsedTime += context.deltaTime;

   m_Destroyed.clear();
   m_Created.clear();
   m_Updated.clear();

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
   // call.
   scene.Each<const Script>([&](const Entity entity, const Script& script) {
      if (script.ClassName.empty()) {
         return;
      }
      const uint64_t handle = ToScriptHandle(entity, m_Session);
      const auto [instance, isNew] = m_Instances.try_emplace(entity, script.ClassName);
      if (isNew) {
         const std::string& className = instance->second;
         m_Created.push_back({.entity = handle, .className = className.data(), .classNameLength = ToCount(className.size())});
      }
      m_Updated.push_back(handle);
   });

   RunScripts(context.deltaTime);
}


void ScriptSystem::Reset() {
   if (!m_Instances.empty() && m_Scene && m_Actions) {
      m_Destroyed.clear();
      m_Created.clear();
      m_Updated.clear();
      for (const auto& [entity, className] : m_Instances) {
         m_Destroyed.push_back(ToScriptHandle(entity, m_Session));
      }
      RunScripts(0.0f);
   }
   m_Instances.clear();
   m_ReportedStaleHandles.clear();
   m_ElapsedTime = 0.0f;
   // Session 0 is never used, so that no live entity's script handle is ever 0, the null handle.
   m_Session = m_Session == std::numeric_limits<uint32_t>::max() ? 1 : m_Session + 1;
}


const ScriptStatistics& ScriptSystem::GetStatistics() const {
   return m_Statistics;
}


void ScriptSystem::RunScripts(const float deltaTime) {
   if (m_Destroyed.empty() && m_Created.empty() && m_Updated.empty()) {
      return;
   }

   ScriptContext context{.scene = *m_Scene, .actions = *m_Actions, .session = m_Session, .reportedStaleHandles = m_ReportedStaleHandles};
   const ScriptUpdate update{
      .context = &context,
      .destroyed = m_Destroyed.data(),
      .created = m_Created.data(),
      .updated = m_Updated.data(),
      .destroyedCount = ToCount(m_Destroyed.size()),
      .createdCount = ToCount(m_Created.size()),
      .updatedCount = ToCount(m_Updated.size()),
      .deltaTime = deltaTime,
      .elapsedTime = m_ElapsedTime,
   };
   if (!m_Host.UpdateScripts(update)) {
      PKZL_CORE_LOG_ERROR("Running scripts failed (see the exception above)");
   }

   ++m_Statistics.managedCallCount;
   m_Statistics.createdCount = static_cast<uint32_t>(m_Created.size());
   m_Statistics.updatedCount = static_cast<uint32_t>(m_Updated.size());
   m_Statistics.destroyedCount = static_cast<uint32_t>(m_Destroyed.size());
}

}
