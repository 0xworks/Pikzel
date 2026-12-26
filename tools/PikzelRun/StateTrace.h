#pragma once

#include "Pikzel/Scene/Entity.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Pikzel {

class ComponentRegistry;
class Scene;
struct FieldDescription;
struct ComponentDescription;

// Records values from a running scene, frame by frame, as a table: how a jump's height changes,
// when a door opens, what a script's timer says. It answers what logging from a script would,
// without changing the script.
//
// What to record is written "Entity:Component.field", by the names the scene file uses:
//
//    Player:Transform.translation         a component's field
//    Player:WorldTransform.translation    where the entity is in the world (also rotation, scale)
//    Player:Animator.inputs.Speed         one entry of a field that holds values by name
//    Player:Script.Health                 a field the entity's script exposes, as it is now
//
// The entity is given by name or by its id in the scene file. Of several with the same name, one is
// recorded, and a warning says so. It is looked for every frame, since it may be spawned part way through, or
// belong to a scene the game changes to; its cells are empty while there is none.
//
// Each value is a column of the table, and each part of a vector or rotation one of its own. A
// script field's type is known only once its script runs, so the table is put together at the end.
class StateTrace {
public:
   // Returns the values of an entity's script's exposed fields, as ScriptSystem::GetScriptFields
   // does. Passed in so that a trace needs no .NET unless it reads a script.
   using ScriptFieldReader = std::function<std::optional<std::string>(Entity)>;

   // The registry must outlive the trace.
   StateTrace(const ComponentRegistry& components, ScriptFieldReader readScriptFields);

   // Records what target names, in each Record from here on. Throws std::runtime_error if it is not
   // written as above, or names a component or field there is none of, or whose type cannot be
   // written in a table.
   void Add(std::string_view target);

   // Records a row: the values as they are now, after frame.
   void Record(const Scene& scene, int frame, float time);

   // The table, as CSV with a line of headings.
   std::string ToCsv() const;

   // The targets that had no value in any frame: most likely a mistake in a name.
   std::vector<std::string> GetMissingTargets() const;

private:
   // Which part of a WorldTransform to record.
   enum class WorldPart {
      Translation,
      Rotation,
      Scale,
   };

   struct Target {
      std::string text;
      std::string entityName;
      // Exactly one of these three says what to read.
      const FieldDescription* field = nullptr;
      std::optional<WorldPart> worldPart;
      std::string scriptField;
      // With field: the component it is a field of, and, for one that holds values by name, which.
      const ComponentDescription* component = nullptr;
      std::string key;
      // The entity, as last found.
      Entity entity;
      bool isDuplicateReported = false;
      // How many columns it takes, once it has had a value.
      std::size_t columnCount = 0;
   };

   struct Row {
      int frame = 0;
      float time = 0.0f;
      // For each target, its parts, or none if it had no value.
      std::vector<std::vector<std::string>> values;
   };

   static void FindEntity(const Scene& scene, Target& target);
   std::vector<std::string> Read(const Scene& scene, const Target& target) const;

   const ComponentRegistry& m_Components;
   ScriptFieldReader m_ReadScriptFields;
   std::vector<Target> m_Targets;
   std::vector<Row> m_Rows;
};

}
