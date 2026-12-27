#pragma once

#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/EntitySnapshot.h"

#include <cstddef>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Pikzel {

class ComponentRegistry;
class Scene;
struct EditorContext;

// How one entity changed in an edit. A missing before means the edit created the entity; a
// missing after means it destroyed it.
struct EntityChange {
   std::optional<EntitySnapshot> before;
   std::optional<EntitySnapshot> after;
};

// One step of undo: everything a single user action changed, with a description for the Edit
// menu ("Move Lamp").
struct SceneEdit {
   std::string description;
   // Every entity the edit created, destroyed, changed or moved in the hierarchy, each once. Not
   // those that only have other neighbours now (see RestoreEntities). Parents come before their children
   // where one order can do that both before and after, so that children are destroyed first.
   std::vector<EntityChange> changes;
   // The entities the user acted on, for undoing and redoing to select those that then exist, the
   // last of them active: a deletion of three entities selects all three when undone, but not their
   // descendants, which are in changes too. Empty for a step about one entity, or none in
   // particular: the first of changes that exists is selected.
   std::vector<Id> subjects;
};

// The Ids of entities, for SceneEdit::subjects, with the active one last if it is among them, so that
// undoing and redoing a step leaves the same entity active.
std::vector<Id> GetSubjects(const EditorContext& context, std::span<const Entity> entities);

// The editor's undo and redo history.
//
// Each step records the state of the entities it changed, before and after, rather than a
// command that knows how to reverse itself. Undoing restores the "before" snapshots, and
// redoing the "after" ones (see EntitySnapshot.h). The alternative, the command pattern, has a
// class per kind of edit (SetFieldCommand, AddComponentCommand, ImportModelCommand, ...), each
// with its own Do and Undo. That stores less, but every new kind of edit needs a new command
// and a correct inverse, and edits made directly by ImGui widgets and ImGuizmo would have to be
// turned into commands after the fact anyway. With snapshots there is one mechanism: whatever
// changed, put it back. The cost is memory, a copy of each changed entity's components, which
// is small for the edits a person makes by hand; an imported model's step holds a copy of
// every entity in it.
//
// Entities are referred to by Id (see EntitySnapshot.h), so a step stays valid after earlier
// steps destroyed and recreated its entities. Steps must be undone and redone in order, which
// the history guarantees; it is cleared when another scene is opened, since its Ids mean
// nothing in another scene.
class UndoHistory {
public:
   // Adds edit as the newest step, discarding any steps that had been undone. The oldest step
   // is dropped once there are more than s_MaxEdits.
   void Record(SceneEdit edit);

   // Discards every step. The scene as it is now counts as saved, since the history is cleared
   // when new contents are loaded.
   void Clear();

   bool CanUndo() const;
   bool CanRedo() const;

   // The descriptions of the steps Undo and Redo would apply. Empty if there are none.
   std::string_view GetUndoDescription() const;
   std::string_view GetRedoDescription() const;

   // Remembers the current step as the one the document was saved at. IsSaved is then true
   // whenever the history is back at that step, including after undoing or redoing to it. Once
   // the saved step can no longer be reached (it was undone and new steps recorded in its place,
   // or it was dropped as the oldest), IsSaved stays false until the next MarkSaved.
   void MarkSaved();
   bool IsSaved() const;

   // Reverse or reapply a step, returning the entities for the editor to select (see
   // SceneEdit::subjects). Empty if none of them exists afterwards.
   std::vector<Entity> Undo(Scene& scene, const ComponentRegistry& registry);
   std::vector<Entity> Redo(Scene& scene, const ComponentRegistry& registry);

private:
   static constexpr std::size_t s_MaxEdits = 256;

   // Edits before m_Next are applied, and Undo goes back to the one just before it; those from
   // m_Next on have been undone, and Redo reapplies m_Next.
   std::deque<SceneEdit> m_Edits;
   std::size_t m_Next = 0;
   // The value m_Next had when the document was saved; empty if that state can no longer be
   // reached. An index rather than a counter of changes, so that undoing back to it counts.
   std::optional<std::size_t> m_Saved = 0;
};

// Turns edits made in place, by widgets to one entity or by the gizmo to one or several, into undo
// steps.
//
// ImGui widgets and ImGuizmo write straight into the values they are given, so by the time a
// panel learns that something changed, the old value is gone. The recorder therefore captures
// the entities' state before the widgets are drawn, each frame, for as long as no edit is under
// way. That is a copy of a few components per entity per frame, which for one entity costs
// nothing worth measuring. When an edit finishes, the state captured before it and the state now
// become one undo step.
//
// An edit is under way while a widget is held (a drag, a text field being typed in), so a
// whole drag becomes one step rather than one per frame. Single-click edits, such as a
// checkbox, finish in the frame they happen.
//
// Entities that are changed by the caller once a widget reports an edit, rather than by the widget
// itself, need not be captured every frame: Include captures them when there is something to do, which
// is what lets the properties panel edit hundreds of entities at once at no cost between edits.
class EntityEditRecorder {
public:
   // Call before drawing anything that may edit entity, or entities. Captures their state, unless
   // an edit is under way.
   void Begin(const Scene& scene, const ComponentRegistry& registry, Entity entity);
   void Begin(const Scene& scene, const ComponentRegistry& registry, std::span<const Entity> entities);

   // Call between Begin and End, before changing entities other than those Begin was given: adds them
   // to the step, capturing the state of each the first time it is included in an edit.
   void Include(const Scene& scene, const ComponentRegistry& registry, std::span<const Entity> entities);

   // Call after. isChanged says whether anything was changed this frame, and isUnderWay
   // whether an edit is still in progress. Once there have been changes and the edit is no
   // longer in progress, records them as one step, with the description given with the first
   // change.
   void End(EditorContext& context, bool isChanged, bool isUnderWay, std::string_view description);

private:
   std::vector<EntitySnapshot> m_Before;
   std::string m_Description;
   bool m_IsChanged = false;
};

}
