#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/EntitySnapshot.h"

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

// Reverts the change the instance entity is part of has made to one component of entity (see
// RevertPrefabOverride): just field, or the whole component if field is empty. Records the step.
void RevertPrefabChange(EditorContext& context, Entity entity, std::string_view component, std::string_view field);

// Reverts every change made to the instance whose root is instanceRoot, its added entities
// included (see RevertPrefabInstance), and records the step.
void RevertPrefabChanges(EditorContext& context, Entity instanceRoot);

// Records one step from the states of a set of entities before and after a change that may have
// created, destroyed or moved any of them, such as updating a prefab instance: an entity in only
// before was destroyed, one in only after created. The changes are put in an order that restores
// parents before their children both ways (undoing and redoing), whichever hierarchy each side
// had, if there is one: none is when a parent and child swapped places, which UndoHistory allows
// for. Entities captured more than once on a side (an instance inside another, captured with
// both) count once.
void RecordEntitiesEdit(EditorContext& context, std::string description, std::vector<EntitySnapshot> before, std::vector<EntitySnapshot> after);

// Copies entity and all of its descendants (see InstantiateCopies), as the last child of
// entity's parent, selects the copy and records the step. References within the copied subtree
// point at the copies; references to anything else still point where they did.
Entity DuplicateEntity(EditorContext& context, Entity entity);

// Destroys entity and all of its descendants, as one step. The selection is cleared if it was
// any of them.
void DeleteEntity(EditorContext& context, Entity entity);

// A prefab has exactly one root entity (see GetPrefabRoot), so while one is being edited
// (EditorContext::isPrefab) its root cannot be deleted or duplicated (the copy would be a second
// root), and nothing else can become a root. These say what the panels may offer.

// Whether entity is the root of the prefab being edited. False in a scene.
bool IsPrefabRoot(const EditorContext& context, Entity entity);

// The parent for something added without one, such as a model dropped on the viewport: none in a
// scene, where it becomes a root, and the root in a prefab, which must keep its one root. Null in
// a prefab without exactly one root, which nothing can then be added to this way.
Entity GetTopLevelParent(const EditorContext& context);

// Whether entity can be moved under newParent (null meaning "make it a root"): not under
// itself or one of its own descendants, which would make the hierarchy a cycle, not where it
// already is, not to the top of a prefab (see IsPrefabRoot), and not an entity made from a
// prefab entity, other than an instance's root, since reparenting within instances is not
// supported yet (see Scene/Prefab.h).
bool CanReparent(const EditorContext& context, Entity entity, Entity newParent);

// Moves entity, with its descendants, to be the last child of newParent, or a root if
// newParent is null, and records the step. CanReparent must be true.
//
// The entity keeps its place in the world, as it does in most editors: its Transform is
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
void ReparentEntity(EditorContext& context, Entity entity, Entity newParent);

}
