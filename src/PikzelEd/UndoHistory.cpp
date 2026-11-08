#include "PikzelEd/UndoHistory.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/Panels/Panel.h"

#include <algorithm>
#include <ranges>
#include <utility>

namespace Pikzel {

namespace {

const Id& GetId(const EntityChange& change) {
   return change.before ? change.before->id : change.after->id;
}


// Makes the scene match one side of an edit. Going forwards (redo) the changes are applied in
// order, so parents are recreated before their children; going backwards (undo) in reverse,
// so children are dealt with before their parents. A change whose state on this side is
// missing destroys the entity, unless destroying its parent already did.
Entity Apply(Scene& scene, const ComponentRegistry& registry, const SceneEdit& edit, const bool isUndo) {
   const auto applyChange = [&](const EntityChange& change) {
      const std::optional<EntitySnapshot>& state = isUndo ? change.before : change.after;
      if (state) {
         RestoreEntity(scene, registry, *state);
      } else if (const Entity entity = scene.FindEntity(GetId(change)); !entity.IsNull()) {
         scene.DestroyEntity(entity);
      }
   };
   if (isUndo) {
      std::ranges::for_each(edit.changes | std::views::reverse, applyChange);
   } else {
      std::ranges::for_each(edit.changes, applyChange);
   }

   for (const EntityChange& change : edit.changes) {
      if (const Entity entity = scene.FindEntity(GetId(change)); !entity.IsNull()) {
         return entity;
      }
   }
   return {};
}

}


void UndoHistory::Record(SceneEdit edit) {
   m_Edits.erase(m_Edits.begin() + static_cast<std::ptrdiff_t>(m_Next), m_Edits.end());
   m_Edits.push_back(std::move(edit));
   if (m_Edits.size() > s_MaxEdits) {
      m_Edits.pop_front();
   }
   m_Next = m_Edits.size();
}


void UndoHistory::Clear() {
   m_Edits.clear();
   m_Next = 0;
}


bool UndoHistory::CanUndo() const {
   return m_Next > 0;
}


bool UndoHistory::CanRedo() const {
   return m_Next < m_Edits.size();
}


std::string_view UndoHistory::GetUndoDescription() const {
   return CanUndo() ? std::string_view(m_Edits[m_Next - 1].description) : std::string_view();
}


std::string_view UndoHistory::GetRedoDescription() const {
   return CanRedo() ? std::string_view(m_Edits[m_Next].description) : std::string_view();
}


Entity UndoHistory::Undo(Scene& scene, const ComponentRegistry& registry) {
   if (!CanUndo()) {
      return {};
   }
   --m_Next;
   return Apply(scene, registry, m_Edits[m_Next], true);
}


Entity UndoHistory::Redo(Scene& scene, const ComponentRegistry& registry) {
   if (!CanRedo()) {
      return {};
   }
   ++m_Next;
   return Apply(scene, registry, m_Edits[m_Next - 1], false);
}


void EntityEditRecorder::Begin(const Scene& scene, const ComponentRegistry& registry, const Entity entity) {
   if (!m_IsChanged) {
      m_Before = CaptureEntity(scene, registry, entity);
   }
}


void EntityEditRecorder::End(EditorContext& context, const bool isChanged, const bool isUnderWay, const std::string_view description) {
   if (isChanged && !m_IsChanged) {
      m_IsChanged = true;
      m_Description = description;
   }
   if (!m_IsChanged || isUnderWay) {
      return;
   }
   m_IsChanged = false;

   // The entity may be gone, if the edit was left pending while another scene was opened.
   std::optional<EntitySnapshot> before = std::exchange(m_Before, std::nullopt);
   const Entity entity = before ? context.scene.FindEntity(before->id) : Entity();
   if (entity.IsNull()) {
      return;
   }
   SceneEdit edit{.description = std::move(m_Description)};
   edit.changes.push_back({.before = std::move(before), .after = CaptureEntity(context.scene, context.components, entity)});
   context.history.Record(std::move(edit));
}

}
