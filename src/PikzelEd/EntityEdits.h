#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/EntitySnapshot.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// Edits to the scene's set of entities and their hierarchy, made by the user from the editor's
// menus and panels, each recorded as one undo step (see UndoHistory.h).
//
// Edits to an entity's components are made in place by widgets and recorded by
// EntityEditRecorder. These are different: each is a single action, finished as soon as it is
// made, so it can capture the state before, make the change, capture the state after and
// record the step in one go.
//
// None of these may be called while the scene is being iterated (inside Scene::Each or
// Scene::ForEachChild), since they create, destroy or move entities. Panels that draw from
// inside such a loop note what was asked for and call these afterwards.
//
// Those that take a set of entities act on the topmost of them (see GetTopmostEntities), each with
// its descendants, as one undo step. They do all of what was asked or none of it: where a rule
// forbids it for any of the entities, a function beside the edit says why, for the panels to show,
// and the edit must not be made. Doing the part that is allowed would leave the user to work out
// which of the entities it was.
namespace Pikzel {

class Scene;
struct EditorContext;

// Creates an entity named "Entity", as the last child of parent or as a root if parent is
// null, selects it and records the step.
Entity CreateEntity(EditorContext& context, Entity parent);

// Creates a primitive shape with a matching collider (see InstantiatePrimitive), as the last
// child of parent or as a root if parent is null, selects it and records the step.
Entity CreatePrimitive(EditorContext& context, PrimitiveShape shape, Entity parent);

// Creates the entities of the model asset with id model (see InstantiateModel), under parent
// or as a root if parent is null, selects the new root and records the step. Waits for the
// model to load if it is not loaded yet: a model is only its hierarchy, which loads quickly,
// and its meshes are loaded by the renderer once they are needed. Returns null, having logged
// why, if the model fails to load.
Entity InstantiateModelAsset(EditorContext& context, AssetId model, Entity parent);

// Creates an instance of the prefab asset with id prefab (see InstantiatePrefab), under parent or
// as a root if parent is null, selects its root and records the step. The prefab comes from the
// context's PrefabLibrary, loading it if need be. Returns null, having logged why, if it cannot be
// loaded, or if the context's scene is itself a prefab (EditorContext::isPrefab).
Entity InstantiatePrefabAsset(EditorContext& context, AssetId prefab, Entity parent);

// Reverts the changes that prefab instances have made to one component of entities, which are part of
// them (see RevertPrefabOverride): just field, or the whole component if field is empty. Those that
// have not changed it, or are in no instance, stay as they are. Records one step.
void RevertPrefabChange(EditorContext& context, std::span<const Entity> entities, std::string_view component, std::string_view field);

// Reverts every change made to the instance whose root is instanceRoot, its added entities
// included (see RevertPrefabInstance), and records the step.
void RevertPrefabChanges(EditorContext& context, Entity instanceRoot);

// Records one step from the states of a set of entities before and after a change that may have
// created, destroyed or moved any of them, such as updating a prefab instance: an entity in only
// before was destroyed, one in only after created. The changes are put in an order that restores
// parents before their children both ways (undoing and redoing), whichever hierarchy each side
// had, if there is one: none is when a parent and child swapped places, which UndoHistory allows
// for. Entities captured more than once on a side (an instance inside another, captured with
// both) count once. subjects are the entities the user acted on, if there are several (see
// SceneEdit::subjects).
void RecordEntitiesEdit(EditorContext& context, std::string description, std::vector<EntitySnapshot> before, std::vector<EntitySnapshot> after, std::vector<Id> subjects = {});

// Makes the context's scene match contents as one step: for recovering a document's unsaved changes
// from its auto-saved copy, and for reverting it to its file, either of which can then be undone. The
// scene is changed in place (see RestoreScene), as stopping play does, so entities in both keep their
// handles, and the selection with them.
void ReplaceSceneContents(EditorContext& context, const Scene& contents, std::string description);

// Copies entities and all of their descendants (see InstantiateCopies), each as the last child of its
// original's parent, selects the copies, the active entity's copy active, and records the step.
// References within the copied set point at the copies, including from one of entities to another;
// references to anything else still point where they did. Returns the copies of the topmost
// entities. GetRootRefusal must be empty.
std::vector<Entity> DuplicateEntities(EditorContext& context, std::span<const Entity> entities);

// Destroys entities and all of their descendants, removing them from the selection, and records the
// step. GetRootRefusal must be empty.
void DeleteEntities(EditorContext& context, std::span<const Entity> entities);

// Puts copies of entities and all of their descendants on the context's clipboard, in place of what
// was there. Changes nothing in the scene, so it records no step.
void CopyEntities(EditorContext& context, std::span<const Entity> entities);

// CopyEntities, then DeleteEntities, as one step. Pasting makes new entities, with new Ids, so
// references to the ones cut from entities left behind are not to the ones pasted: to move entities
// within a scene, MoveEntities keeps them. GetRootRefusal must be empty.
void CutEntities(EditorContext& context, std::span<const Entity> entities);

// Creates copies of what is on the clipboard, selects them and records the step. Returns the
// topmost of them. GetPasteRefusal must be empty.
//
// They go beside the active entity, as the last children of its parent, so that copying and pasting
// at once does what DuplicateEntities does; at the top if nothing is selected; and under the root of
// a prefab being edited rather than beside it. Each keeps the place in the world it was copied from,
// as when reparenting, whatever the parents are, except that one attached to a joint (see Socket)
// keeps its place on the joint.
//
// References within what was copied point at the copies. The others still name the entities they
// did, which is right in the same scene, where they are found; in another they find nothing, until
// they are set again. They are kept, rather than cleared, as nothing is lost by it, and pasting back
// where the entities came from makes them good again.
//
// A pasted prefab instance follows its prefab as it is now, keeping what it had changed when it was
// copied.
std::vector<Entity> PasteEntities(EditorContext& context);

// Why the clipboard cannot be pasted, for telling the user: a prefab cannot hold prefab instances
// yet, and must have a root to paste under. Empty if it can be.
std::string_view GetPasteRefusal(const EditorContext& context);

// A prefab has exactly one root entity (see GetPrefabRoot), so while one is being edited
// (EditorContext::isPrefab) its root cannot be cut, deleted or duplicated (the copy would be a second
// root), and nothing else can become a root. These say what the panels may offer.

// Whether entity is the root of the prefab being edited. False in a scene.
bool IsPrefabRoot(const EditorContext& context, Entity entity);

// The parent for something added without one, such as a model dropped on the viewport: none in a
// scene, where it becomes a root, and the root in a prefab, which must keep its one root. Null in
// a prefab without exactly one root, which nothing can then be added to this way.
Entity GetTopLevelParent(const EditorContext& context);

// Why entities cannot be cut, deleted or duplicated, for telling the user: one of them is the root of the
// prefab being edited. Empty if they can be.
std::string_view GetRootRefusal(const EditorContext& context, std::span<const Entity> entities);

// Why entities cannot be moved under newParent (null meaning "make them roots"), before nextSibling (null
// meaning "last"), for telling the user: not under themselves or their own descendants, which would make the hierarchy a cycle, not
// to the top of a prefab (see IsPrefabRoot), and not an entity made from a prefab entity, other
// than an instance's root, whose parent and order are the prefab's (see Scene/Prefab.h). A move that
// would leave everything where it is, is refused too. Empty if they can be moved.
std::string_view GetMoveRefusal(const EditorContext& context, std::span<const Entity> entities, Entity newParent, Entity nextSibling = {});

// Moves entities, with their descendants, to be children of newParent, or roots if newParent is null,
// and records the step. They go together, in the order the hierarchy had them, just before nextSibling,
// which must be a child of newParent, or last if it is null. nextSibling may be one of entities: they
// then go before the first sibling after it that is not. With their own parent, this only changes their
// order, and their Transforms are left alone. GetMoveRefusal must be empty.
//
// An entity given a new parent keeps its place in the world, as it does in most editors: its Transform is
// recomputed relative to the new parent. Scene::SetParent on its own keeps the Transform
// instead, which would make the entity jump when the parents' placements differ. The new
// Transform is exact, whatever the new parent's scale, because the hierarchy never shears (see
// CombineTransforms). The one exception is a new parent with a zero scale on some axis, which
// flattens everything under it on that axis: the translation and scale on that axis are left
// as they were (see RelativeTransform). An entity attached to a joint (see Socket) moving
// between two skeletons is carried to the new one's joint that the old joint maps to (see
// Retarget), with its offset corrected so that it keeps its place on the character
// (RetargetAttachment): a sword moves from "mixamorig:RightHand" to "hand_r", still in the
// hand. Moving between characters of one skeleton, or of skeletons too unlike to map, it keeps
// its joint name and Transform.
void MoveEntities(EditorContext& context, std::span<const Entity> entities, Entity newParent, Entity nextSibling = {});

}
