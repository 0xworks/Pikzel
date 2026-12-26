#pragma once

#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/Entity.h"
#include "PikzelContent/FieldPath.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// Looking at and changing scene and prefab files.
//
// Entities are named as the file names them, or by their Ids. A '*' in a name stands for any text,
// so "Lamp*:Light.intensity" is the intensity of every lamp's light. Otherwise a name that several
// entities have is refused rather than guessed at, listing their Ids.
namespace Pikzel {

class ComponentRegistry;
class Scene;
struct ContentLookup;
struct Script;

// The whole scene, a line for each entity, indented below its parent: its name, its Id, and the
// components it has besides the Name and Transform that every entity does.
std::string OutlineScene(const Scene& scene, const ComponentRegistry& components);

// What the target names, as JSON, one line for each entity it names. An entity is written as in its
// file; a component or a field, with its entity's name and Id. Throws std::runtime_error if the
// target names nothing.
std::string QueryScene(const Scene& scene, const ComponentRegistry& components, const ContentTarget& target, const std::filesystem::path& baseDirectory);

// A change to a scene:
//
//    set <target field> <value>      change a field, of every entity the target names
//    add <entity> [<parent>]         create an entity, with the name
//    add <entity>:<component>        give an entity a component, with its default values
//    remove <entity>                 remove an entity and those below it
//    remove <entity>:<component>     remove a component
//    remove <target field>           put a field back to its default, or remove part of it
struct ContentEdit {
   enum class Kind {
      Set,
      Add,
      Remove,
   };

   Kind kind = Kind::Set;
   ContentTarget target;
   // For Set, the value; for Add, the parent, or empty.
   std::string value;
};

struct ScriptedEdit {
   int line = 0;
   ContentEdit edit;
};

// Reads a script of changes, one to a line as above. A target or parent with spaces in it is in
// double quotes. A value is the rest of its line, as it is. Blank lines, and those starting with
// '#', are skipped. Throws std::runtime_error, with the line's number, for any other line.
std::vector<ScriptedEdit> ParseEditScript(std::string_view text);

// Makes changes to a scene as the editor would, so that the saved file is one it could have saved.
//
// That matters for prefab instances. What an instance has changed is only kept when its prefab next
// changes if it is recorded as an override (see Pikzel/Scene/Prefab.h), so the instances edited are
// first brought up to date with their prefabs, and Finish then records what is different.
class SceneEditor {
public:
   // All of these must outlive the editor.
   SceneEditor(Scene& scene, const ComponentRegistry& components, const ContentLookup& lookup, std::filesystem::path baseDirectory);

   // Makes the change, and returns what was changed or added, as QueryScene writes it. Throws
   // std::runtime_error if it cannot be made, when the scene may be left part changed: the caller
   // should not save it.
   std::string Apply(const ContentEdit& edit);

   // Call after the last change, before saving. Throws std::runtime_error if the changes have left a
   // reference to an entity they removed.
   void Finish();

private:
   // The entities name names, with the prefab instances they are part of brought up to date.
   std::vector<Entity> FindEntitiesToEdit(const std::string& name);
   ValueContext MakeValueContext() const;
   std::string Add(const ContentTarget& target, const std::string& parentName);
   std::string Set(const ContentTarget& target, const std::string& value);
   void SetScriptValue(Script& script, std::string_view name, const std::string& text, const std::string& what);
   // Returns how many entities it changed or removed.
   std::size_t Remove(const ContentTarget& target);

private:
   Scene& m_Scene;
   const ComponentRegistry& m_Components;
   const ContentLookup& m_Lookup;
   std::filesystem::path m_BaseDirectory;
   // The roots of the prefab instances changed so far.
   std::unordered_set<Id> m_Instances;
   // The references that already led nowhere, which are not this editor's to refuse.
   std::vector<std::string> m_UnresolvedReferences;
};

}
