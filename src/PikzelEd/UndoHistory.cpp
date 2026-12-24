#include "PikzelEd/UndoHistory.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorContext.h"

#include <ranges>
#include <unordered_set>
#include <utility>

namespace Pikzel {

namespace {

const Id&
GetId(const EntityChange& change) {
   return change.before ? change.before->id : change.after->id;
}


// Makes the scene match one side of an edit, in two passes. First every entity that has a
// state on this side is restored, parents before their children, so that each parent has been
// recreated (undoing a deletion or redoing an import) and moved to its own place first. Then
// every entity that has none is destroyed, in reverse, so children go before their parents,
// unless destroying the parent already took them. Restoring first means a destroyed entity's
// children that the edit keeps have already been moved elsewhere by then.
//
// The changes are normally in an order that has parents first on both sides, and one time round
// the loop restores them all. No order does when a parent and child swapped places, as they can
// in a step that replaces the whole scene (see EditorDocument::ReplaceContents), so an entity
// whose parent is still waiting to be restored is left for the next time round. A side is a tree,
// so every time round restores something.
Entity
Apply(Scene& scene, const ComponentRegistry& registry, const SceneEdit& edit, const bool isUndo) {
   const auto getState = [isUndo](const EntityChange& change) -> const std::optional<EntitySnapshot>& {
      return isUndo ? change.before : change.after;
   };
   std::unordered_set<Id> waiting;
   for (const EntityChange& change : edit.changes) {
      if (getState(change)) {
         waiting.insert(GetId(change));
      }
   }
   while (!waiting.empty()) {
      for (const EntityChange& change : edit.changes) {
         const std::optional<EntitySnapshot>& state = getState(change);
         if (state && waiting.contains(state->id) && !waiting.contains(state->parent)) {
            RestoreEntity(scene, registry, *state);
            waiting.erase(state->id);
         }
      }
   }
   for (const EntityChange& change : edit.changes | std::views::reverse) {
      if (getState(change)) {
         continue;
      }
      if (const Entity entity = scene.FindEntity(GetId(change)); !entity.IsNull()) {
         scene.DestroyEntity(entity);
      }
   }

   for (const EntityChange& change : edit.changes) {
      if (const Entity entity = scene.FindEntity(GetId(change)); !entity.IsNull()) {
         return entity;
      }
   }
   return {};
}

}


void
UndoHistory::Record(SceneEdit edit) {
   m_Edits.erase(m_Edits.begin() + static_cast<std::ptrdiff_t>(m_Next), m_Edits.end());
   if (m_Saved && *m_Saved > m_Next) {
      m_Saved.reset();
   }
   m_Edits.push_back(std::move(edit));
   if (m_Edits.size() > s_MaxEdits) {
      m_Edits.pop_front();
      if (m_Saved) {
         m_Saved = *m_Saved > 0 ? std::optional(*m_Saved - 1) : std::nullopt;
      }
   }
   m_Next = m_Edits.size();
}


void
UndoHistory::Clear() {
   m_Edits.clear();
   m_Next = 0;
   m_Saved = 0;
}


bool
UndoHistory::CanUndo() const {
   return m_Next > 0;
}


bool
UndoHistory::CanRedo() const {
   return m_Next < m_Edits.size();
}


std::string_view
UndoHistory::GetUndoDescription() const {
   return CanUndo() ? std::string_view(m_Edits[m_Next - 1].description) : std::string_view();
}


std::string_view
UndoHistory::GetRedoDescription() const {
   return CanRedo() ? std::string_view(m_Edits[m_Next].description) : std::string_view();
}


void
UndoHistory::MarkSaved() {
   m_Saved = m_Next;
}


bool
UndoHistory::IsSaved() const {
   return m_Saved == m_Next;
}


Entity
UndoHistory::Undo(Scene& scene, const ComponentRegistry& registry) {
   if (!CanUndo()) {
      return {};
   }
   --m_Next;
   return Apply(scene, registry, m_Edits[m_Next], true);
}


Entity
UndoHistory::Redo(Scene& scene, const ComponentRegistry& registry) {
   if (!CanRedo()) {
      return {};
   }
   ++m_Next;
   return Apply(scene, registry, m_Edits[m_Next - 1], false);
}


void
EntityEditRecorder::Begin(const Scene& scene, const ComponentRegistry& registry, const Entity entity) {
   if (!m_IsChanged) {
      m_Before = CaptureEntity(scene, registry, entity);
   }
}


void
EntityEditRecorder::End(EditorContext& context, const bool isChanged, const bool isUnderWay, const std::string_view description) {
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
