#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Core/EulerAngles.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/Entity.h"

#include <any>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Editing the components of several entities at once, for the properties panel.
//
// The panel draws the active entity's components, with the same widgets as when it alone is selected,
// and they write into its components alone. What the widgets changed is then found by comparing the
// component with a copy made just before they were drawn, and only that is copied to the other
// entities. So a section needs nothing of its own to edit several entities, whether it is generated
// from the component's fields or written by hand, and what differs between the entities stays as it
// is. Comparing around the widgets, rather than from one frame to the next, is what keeps changes made
// by anything else (animation, physics, scripts) from being taken for edits.
//
// "What changed" is as fine as a person's edit is: one axis of a vector, one angle of a rotation,
// one entry of a map. A color is copied whole, since it is picked as one thing, and most changes to
// its hue change only some of its channels. The value is set, never offset, whether it was typed or
// dragged: that is the one rule for every field, a Transform's included. Moving entities together is
// what the gizmo is for.
//
// Some values mean something only to one entity, or to entities that have something else in common
// (see UnsharedReason). They are copied only where they mean the same, and CompareEntities says how
// many entities that leaves out, for the panel to show.
namespace Pikzel {

class ComponentRegistry;
class Scene;
struct AnimationVectorInput;
struct ComponentDescription;
struct EditorContext;
struct FieldDescription;
struct ScriptFieldDescription;
struct ScriptFieldValue;

// Why an edit to a field of the active entity is not made to another entity.
enum class UnsharedReason {
   None,
   // The field names a joint, and the other entity's skeleton is a different one.
   Skeleton,
   // The field holds values for a graph's inputs, and the other Animator plays a different graph.
   Graph,
   // The field holds a script's fields, and the other Script's class is different.
   ScriptClass,
   // The field is a list, and the other entity's is not the same: nothing says which of its elements
   // correspond.
   List,
};

// How a field differs between the active entity and the others.
struct FieldComparison {
   std::string_view name;
   bool isDiffering = false;
   // For a field with parts that are edited separately, those that differ: the names in a map, a
   // script's fields, and the numbers of a MeshInstance's material slots.
   std::vector<std::string> differingParts;
   // How many of the other entities an edit to this field is not made to, and why.
   UnsharedReason unsharedReason = UnsharedReason::None;
   std::size_t unsharedCount = 0;

   bool IsPartDiffering(std::string_view part) const;
};

struct ComponentComparison {
   const ComponentDescription* description = nullptr;
   std::vector<FieldComparison> fields;

   const FieldComparison* FindField(std::string_view name) const;
};

struct EntityComparison {
   // The components every one of the entities has, in the order they are registered.
   std::vector<ComponentComparison> shared;
   // The components only some of them have.
   std::vector<const ComponentDescription*> unshared;

   const ComponentComparison* FindShared(const ComponentDescription& description) const;
};

// Compares the components of active with those of others. Name, PrefabInstance and PrefabSource are
// left out: they say which entity, or which part of a prefab, an entity is.
EntityComparison CompareEntities(const Scene& scene, const ComponentRegistry& registry, Entity active, std::span<const Entity> others);

// Adds a component with its default values to those of entities that lack it, and returns those. The
// caller records the step, as for the edits below.
std::vector<Entity> AddMissingComponent(Scene& scene, const ComponentDescription& description, std::span<const Entity> entities);

// Removes a component from those of entities that have it. It must not be a core component.
void RemoveComponent(Scene& scene, const ComponentDescription& description, std::span<const Entity> entities);

// Makes edits to one entity's components to others too. Each function is called once the active
// entity has been edited, in the same frame, with the others; those that lack the component are
// passed over. The caller captures the others for undo first (see EntityEditRecorder::Include).
//
// An object rather than functions because it remembers the angles of the rotations it has edited, as
// a RotationEditor does, and for the same reason (see Core/EulerAngles.h).
class MultiEdit {
public:
   // Copies what differs between before (see ComponentDescription::copy) and active's component now.
   // rotationEdit is the last edit made to a rotation's angles, if any: it says which angle a changed
   // rotation is to have copied. An entity is never made to refer to itself: one that is among others
   // and is chosen as the target of an Entity field keeps the target it had.
   void CopyChanges(Scene& scene, const ComponentDescription& description, const std::any& before, Entity active, std::span<const Entity> others, const std::optional<EulerAngleEdit>& rotationEdit);

   // Copies an edit to a Vector3 or Quaternion input of the graph that the others' Animators play,
   // if it is graph. before is the value shown before the edit, which is the graph's default if the
   // Animator had none of its own: CopyChanges would not know what the default was.
   void CopyGraphVector(Scene& scene, std::span<const Entity> others, AssetId graph, const AnimationVectorInput& input, const std::array<float, 4>& before, const std::array<float, 4>& after, const std::optional<EulerAngleEdit>& rotationEdit);

   // Copies an edit to a script's field to the others whose class is className, and, while playing,
   // to their instances. before is the value shown before the edit: the class's default if none was
   // saved, or the instance's own while playing.
   void CopyScriptField(const EditorContext& context, std::span<const Entity> others, std::string_view className, const ScriptFieldDescription& field, const ScriptFieldValue& before, const ScriptFieldValue& after, const std::optional<EulerAngleEdit>& rotationEdit);

   // Forgets the angles of rotations, for when other entities are selected.
   void Clear();

private:
   // Finds the rotation that rotation becomes by the edit that gave after. name tells it from the
   // entity's other rotations.
   std::array<float, 4> EditRotation(Entity entity, std::string_view name, const std::array<float, 4>& rotation, const std::array<float, 4>& after, const std::optional<EulerAngleEdit>& rotationEdit);
   void CopyField(const FieldDescription& field, const std::string& name, const void* before, const void* after, Entity entity, Id entityId, void* target, const std::optional<EulerAngleEdit>& rotationEdit);

   // The angles last given to a rotation, and the rotation they made, which tells whether something
   // else has changed it since. By the entity's handle and the rotation's name.
   struct Angles {
      std::array<float, 4> rotation = {};
      std::array<float, 3> degrees = {};
   };
   std::map<std::pair<uint32_t, std::string>, Angles> m_Angles;
};

// Edits to the others that need nothing remembered. As for MultiEdit, those without the component are
// passed over.

// Removes a script's field value from the others whose class is className, so that they have the
// class's default again, which their instances are given too while playing. field is null for a saved
// value the class has no field for.
void RemoveScriptFieldValue(const EditorContext& context, std::span<const Entity> others, std::string_view className, std::string_view name, const ScriptFieldDescription* field);

// Gives a material slot of the others' MeshInstances material, or, if it is null, the mesh's own
// again. Those whose mesh has no such slot are passed over. Waits for meshes that are still loading.
void SetMaterialOverrides(const EditorContext& context, std::span<const Entity> others, std::size_t submesh, AssetId material);

}
