#include "PikzelContent/SceneContent.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/EntityReferences.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "PikzelContent/ContentLookup.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

// Every entity, each after its parent, in the order the file has them (see SerializeScene).
template<typename Visit>
void
VisitSubtree(const Scene& scene, const Entity entity, const int depth, Visit&& visit) {
   visit(entity, depth);
   scene.ForEachChild(entity, [&](const Entity child) {
      VisitSubtree(scene, child, depth + 1, visit);
   });
}


template<typename Visit>
void
VisitEntities(const Scene& scene, Visit&& visit) {
   std::vector<Entity> roots;
   scene.Each<const Id>([&](const Entity entity, const Id&) {
      if (scene.GetParent(entity).IsNull()) {
         roots.push_back(entity);
      }
   });
   std::ranges::sort(roots, {}, [&](const Entity entity) {
      return scene.Get<const Id>(entity).Value;
   });
   for (const Entity root : roots) {
      VisitSubtree(scene, root, 0, visit);
   }
}


std::string
GetName(const Scene& scene, const Entity entity) {
   const Name* const name = scene.TryGet<const Name>(entity);
   return name != nullptr ? name->Value : std::string();
}


// Whether text is pattern, in which each '*' stands for any text.
bool
MatchesPattern(const std::string_view pattern, const std::string_view text) {
   const std::size_t star = pattern.find('*');
   if (star == std::string_view::npos) {
      return pattern == text;
   }
   if (!text.starts_with(pattern.substr(0, star))) {
      return false;
   }
   const std::string_view rest = pattern.substr(star + 1);
   for (std::size_t i = star; i <= text.size(); ++i) {
      if (MatchesPattern(rest, text.substr(i))) {
         return true;
      }
   }
   return false;
}


std::vector<Entity>
FindEntities(const Scene& scene, const std::string_view name) {
   Id id;
   const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), id.Value, 16);
   if (name.size() == 16 && error == std::errc() && end == name.data() + name.size()) {
      if (const Entity entity = scene.FindEntity(id); !entity.IsNull()) {
         return {entity};
      }
   }
   std::vector<Entity> named;
   std::vector<Entity> matching;
   VisitEntities(scene, [&](const Entity entity, int) {
      const std::string entityName = GetName(scene, entity);
      if (entityName == name) {
         named.push_back(entity);
      }
      if (MatchesPattern(name, entityName)) {
         matching.push_back(entity);
      }
   });
   if (named.size() > 1) {
      std::string ids;
      for (const Entity entity : named) {
         ids += std::format("{}{}", ids.empty() ? "" : ", ", scene.Get<const Id>(entity));
      }
      throw std::runtime_error(std::format("{} entities are named '{}'. Say which by its id: {}", named.size(), name, ids));
   }
   if (named.empty() && matching.empty()) {
      throw std::runtime_error(std::format("there is no entity '{}'", name));
   }
   return named.empty() ? matching : named;
}


Entity
FindOneEntity(const Scene& scene, const std::string_view name) {
   const std::vector<Entity> entities = FindEntities(scene, name);
   if (entities.size() > 1) {
      throw std::runtime_error(std::format("'{}' names {} entities, where one is wanted", name, entities.size()));
   }
   return entities.front();
}


const ComponentDescription&
FindComponent(const ComponentRegistry& components, const std::string_view name) {
   const ComponentDescription* const component = components.Find(name);
   if (component == nullptr) {
      throw std::runtime_error(std::format("there is no component '{}' (the describe command lists them)", name));
   }
   return *component;
}


// What a target says after its component: one of the component's fields or, for a Script, a field
// its class exposes, which is kept inside the component's own field "fields".
struct FieldPath {
   // Null for a field a script exposes.
   const FieldDescription* field = nullptr;
   std::string name;
   std::string path;
   // "Light.intensity", for messages.
   std::string what;
};


FieldPath
FindFieldPath(const ComponentDescription& component, const ContentTarget& target) {
   const std::string_view text = target.GetRest();
   const std::size_t dot = text.find('.');
   FieldPath result{.name = std::string(text.substr(0, dot)), .path = std::string(dot == std::string_view::npos ? std::string_view() : text.substr(dot + 1))};
   result.what = std::format("{}.{}", component.name, result.name);
   result.field = component.FindField(result.name);
   if (result.field != nullptr && !result.field->settings.isSaved) {
      result.field = nullptr;
   }
   if (result.field == nullptr) {
      if (component.type != typeid(Script)) {
         throw std::runtime_error(std::format("{} has no field '{}', only: {}", component.name, result.name, ListFieldNames(component.fields)));
      }
      if (!result.path.empty()) {
         throw std::runtime_error(std::format("'{}': a script's field is read and set whole", target.text));
      }
   }
   return result;
}


std::optional<Json>
ReadScriptValue(const Script& script, const std::string_view name) {
   if (const auto entries = ReadScriptFields(script.Fields)) {
      const auto found = std::ranges::find(*entries, name, &ScriptFieldEntry::name);
      if (found != entries->end()) {
         return Json::parse(found->text, nullptr, false);
      }
   }
   return std::nullopt;
}


Json
WriteComponentJson(const ComponentDescription& component, const void* object, const std::filesystem::path& baseDirectory) {
   Json json = Json::object();
   for (const FieldDescription& field : component.fields) {
      if (field.settings.isSaved && !IsFieldValueAbsent(field, object)) {
         json[field.name] = WriteField(field, object, baseDirectory);
      }
   }
   return json;
}


// What the target's component or field, or neither, is for each of the entities that has it, as
// QueryScene writes it.
std::string
WriteValues(const Scene& scene, const ComponentRegistry& components, const std::span<const Entity> entities, const ContentTarget& target, const std::filesystem::path& baseDirectory) {
   const ComponentDescription* const component = target.member.empty() ? nullptr : &FindComponent(components, target.GetFirst());
   std::optional<FieldPath> field;
   if (component != nullptr && !target.GetRest().empty()) {
      field = FindFieldPath(*component, target);
   }

   std::string lines;
   for (const Entity entity : entities) {
      Json line = Json::object();
      const std::string id = std::format("{}", scene.Get<const Id>(entity));
      if (component == nullptr) {
         line["id"] = id;
         if (const Entity parent = scene.GetParent(entity); !parent.IsNull()) {
            line["parent"] = std::format("{}", scene.Get<const Id>(parent));
         }
         Json componentsJson = Json::object();
         for (const ComponentDescription& description : components.GetComponents()) {
            if (const void* object = description.tryGetConst(scene, entity)) {
               componentsJson[description.name] = WriteComponentJson(description, object, baseDirectory);
            }
         }
         line["components"] = std::move(componentsJson);
      } else {
         const void* const object = component->tryGetConst(scene, entity);
         if (object == nullptr) {
            continue;
         }
         line["entity"] = GetName(scene, entity);
         line["id"] = id;
         if (!field) {
            line[component->name] = WriteComponentJson(*component, object, baseDirectory);
         } else {
            const std::optional<Json> value = field->field != nullptr ? ReadFieldAt(*field->field, object, field->path, field->what, baseDirectory) : ReadScriptValue(scene.Get<const Script>(entity), field->name);
            if (!value) {
               continue;
            }
            line[target.member] = *value;
         }
      }
      lines += line.dump() + "\n";
   }
   return lines;
}


// Prefab instances are made and kept up to date by the engine, and what their components hold only
// makes sense together with their entities.
void
RequireEditable(const ComponentDescription& component) {
   if (component.type == typeid(PrefabInstance) || component.type == typeid(PrefabSource)) {
      throw std::runtime_error(std::format("{} is kept by the engine, and cannot be edited", component.name));
   }
}


std::vector<std::string>
DescribeUnresolvedReferences(const Scene& scene, const ComponentRegistry& components) {
   std::vector<std::string> references;
   for (const UnresolvedEntityReference& reference : FindUnresolvedEntityReferences(scene, components)) {
      references.push_back(std::format("the {} of '{}' ({}) refers to entity {}, which is not in the scene", reference.component, GetName(scene, reference.entity), scene.Get<const Id>(reference.entity), reference.target));
   }
   return references;
}


std::string_view
TrimSpaces(std::string_view text) {
   const std::size_t start = text.find_first_not_of(" \t\r");
   if (start == std::string_view::npos) {
      return {};
   }
   return text.substr(start, text.find_last_not_of(" \t\r") - start + 1);
}


// The first word of text, which may be in double quotes, removed from it with the spaces after it.
std::string
TakeWord(std::string_view& text) {
   std::size_t length = 0;
   std::string word;
   if (text.starts_with('"')) {
      const std::size_t end = text.find('"', 1);
      if (end == std::string_view::npos) {
         throw std::runtime_error("a quote is not closed");
      }
      word = text.substr(1, end - 1);
      length = end + 1;
   } else {
      length = std::min(text.find_first_of(" \t"), text.size());
      word = text.substr(0, length);
   }
   text = TrimSpaces(text.substr(length));
   return word;
}

}


std::string
OutlineScene(const Scene& scene, const ComponentRegistry& components) {
   std::string outline;
   VisitEntities(scene, [&](const Entity entity, const int depth) {
      const std::string name = GetName(scene, entity);
      outline += std::format("{}{}  {}", std::string(static_cast<std::size_t>(depth) * 3, ' '), name.empty() ? "(no name)" : name, scene.Get<const Id>(entity));
      std::string_view separator = "  ";
      for (const ComponentDescription& component : components.GetComponents()) {
         if (component.isCore || component.type == typeid(Name) || component.type == typeid(PrefabSource) || !component.has(scene, entity)) {
            continue;
         }
         outline += std::format("{}{}", separator, component.name);
         if (component.type == typeid(Script)) {
            outline += std::format("({})", scene.Get<const Script>(entity).ClassName);
         }
         separator = ", ";
      }
      outline += '\n';
   });
   return outline;
}


std::string
QueryScene(const Scene& scene, const ComponentRegistry& components, const ContentTarget& target, const std::filesystem::path& baseDirectory) {
   const std::string lines = WriteValues(scene, components, FindEntities(scene, target.owner), target, baseDirectory);
   if (lines.empty()) {
      throw std::runtime_error(std::format("'{}' has no value: {}", target.text, target.GetRest().empty() ? "the entity has no such component" : "the field is not set, or the entity has no such component"));
   }
   return lines;
}


std::vector<ScriptedEdit>
ParseEditScript(const std::string_view text) {
   std::vector<ScriptedEdit> edits;
   int lineNumber = 0;
   for (std::size_t start = 0; start < text.size();) {
      const std::size_t end = std::min(text.find('\n', start), text.size());
      std::string_view line = TrimSpaces(text.substr(start, end - start));
      start = end + 1;
      ++lineNumber;
      if (line.empty() || line.starts_with('#')) {
         continue;
      }
      try {
         const std::string verb = TakeWord(line);
         ContentEdit edit;
         if (verb == "set") {
            edit.kind = ContentEdit::Kind::Set;
         } else if (verb == "add") {
            edit.kind = ContentEdit::Kind::Add;
         } else if (verb == "remove") {
            edit.kind = ContentEdit::Kind::Remove;
         } else {
            throw std::runtime_error(std::format("'{}' is not set, add or remove", verb));
         }
         edit.target = ParseTarget(TakeWord(line));
         if (edit.kind == ContentEdit::Kind::Set) {
            edit.value = line;
         } else if (!line.empty() && edit.kind == ContentEdit::Kind::Add) {
            edit.value = TakeWord(line);
         }
         if (edit.kind != ContentEdit::Kind::Set && !line.empty()) {
            throw std::runtime_error(std::format("'{}' is left over. A name with spaces in it goes in double quotes", line));
         }
         edits.push_back({.line = lineNumber, .edit = std::move(edit)});
      } catch (const std::exception& e) {
         throw std::runtime_error(std::format("line {}: {}", lineNumber, e.what()));
      }
   }
   return edits;
}


SceneEditor::SceneEditor(Scene& scene, const ComponentRegistry& components, const ContentLookup& lookup, std::filesystem::path baseDirectory)
: m_Scene(scene)
, m_Components(components)
, m_Lookup(lookup)
, m_BaseDirectory(std::move(baseDirectory))
, m_UnresolvedReferences(DescribeUnresolvedReferences(scene, components)) {
}


std::string
SceneEditor::Apply(const ContentEdit& edit) {
   switch (edit.kind) {
      case ContentEdit::Kind::Set:
         return Set(edit.target, edit.value);
      case ContentEdit::Kind::Add:
         return Add(edit.target, edit.value);
      case ContentEdit::Kind::Remove: {
         const std::size_t count = Remove(edit.target);
         const Json line = {{"removed", edit.target.text}, {"count", count}};
         return line.dump() + "\n";
      }
   }
   return {};
}


void
SceneEditor::Finish() {
   for (const Id instance : m_Instances) {
      if (const Entity root = m_Scene.FindEntity(instance); !root.IsNull()) {
         // Found when the instance was first edited.
         const Scene* const prefab = m_Lookup.findPrefab(m_Scene.Get<PrefabInstance>(root).Prefab);
         RecordPrefabOverrides(m_Scene, m_Components, root, *prefab);
      }
   }
   for (const std::string& reference : DescribeUnresolvedReferences(m_Scene, m_Components)) {
      if (!std::ranges::contains(m_UnresolvedReferences, reference)) {
         throw std::runtime_error(reference);
      }
   }
}


std::vector<Entity>
SceneEditor::FindEntitiesToEdit(const std::string& name) {
   bool isUpdated = false;
   for (const Entity entity : FindEntities(m_Scene, name)) {
      // An earlier instance's update may have removed it.
      const Entity root = m_Scene.IsValid(entity) ? FindPrefabInstanceRoot(m_Scene, entity) : Entity();
      if (root.IsNull() || m_Instances.contains(m_Scene.Get<const Id>(root))) {
         continue;
      }
      const AssetId prefabId = m_Scene.Get<PrefabInstance>(root).Prefab;
      const Scene* const prefab = m_Lookup.findPrefab(prefabId);
      if (prefab == nullptr) {
         throw std::runtime_error(std::format("'{}' is part of an instance of prefab {}, which cannot be read, so a change to it could not be kept", GetName(m_Scene, entity), prefabId));
      }
      UpdatePrefabInstance(m_Scene, m_Components, root, *prefab);
      m_Instances.insert(m_Scene.Get<const Id>(root));
      isUpdated = true;
   }
   // Updating may have added and removed entities, so they are looked for again.
   return isUpdated ? FindEntitiesToEdit(name) : FindEntities(m_Scene, name);
}


ValueContext
SceneEditor::MakeValueContext() const {
   return {
      .lookup = m_Lookup,
      .resolveEntity = [this](const std::string_view text) {
         return m_Scene.Get<const Id>(FindOneEntity(m_Scene, text));
      },
      .assetType = {},
      .baseDirectory = m_BaseDirectory,
   };
}


std::string
SceneEditor::Add(const ContentTarget& target, const std::string& parentName) {
   if (target.member.empty()) {
      bool isTaken = false;
      VisitEntities(m_Scene, [&](const Entity entity, int) {
         isTaken = isTaken || GetName(m_Scene, entity) == target.owner;
      });
      if (isTaken) {
         throw std::runtime_error(std::format("there is already an entity '{}'", target.owner));
      }
      Entity parent;
      if (!parentName.empty()) {
         const std::vector<Entity> parents = FindEntitiesToEdit(parentName);
         if (parents.size() > 1) {
            throw std::runtime_error(std::format("'{}' names {} entities, and an entity has one parent", parentName, parents.size()));
         }
         parent = parents.front();
      }
      const Entity entity = m_Scene.CreateEntity(target.owner, parent);
      return WriteValues(m_Scene, m_Components, std::span(&entity, 1), target, m_BaseDirectory);
   }

   if (!parentName.empty()) {
      throw std::runtime_error(std::format("'{}' is left over: a component has no parent", parentName));
   }
   if (!target.GetRest().empty()) {
      throw std::runtime_error(std::format("'{}' is a field, which is set rather than added", target.text));
   }
   const ComponentDescription& component = FindComponent(m_Components, target.GetFirst());
   RequireEditable(component);
   for (const Entity entity : FindEntitiesToEdit(target.owner)) {
      if (component.has(m_Scene, entity)) {
         throw std::runtime_error(std::format("'{}' already has a {}", GetName(m_Scene, entity), component.name));
      }
      component.add(m_Scene, entity);
   }
   return QueryScene(m_Scene, m_Components, target, m_BaseDirectory);
}


std::string
SceneEditor::Set(const ContentTarget& target, const std::string& value) {
   if (target.GetRest().empty()) {
      throw std::runtime_error(std::format("'{}' does not say which field to set, as Player:Light.intensity does", target.text));
   }
   const ComponentDescription& component = FindComponent(m_Components, target.GetFirst());
   RequireEditable(component);
   const FieldPath field = FindFieldPath(component, target);
   ValueContext context = MakeValueContext();
   if (field.field != nullptr) {
      context.assetType = GetWantedAssetType(component.name, *field.field);
   }

   std::vector<Entity> changed;
   for (const Entity entity : FindEntitiesToEdit(target.owner)) {
      void* const object = component.tryGet(m_Scene, entity);
      if (object == nullptr) {
         continue;
      }
      if (field.field != nullptr) {
         SetFieldAt(*field.field, object, field.path, value, field.what, context);
      } else {
         SetScriptValue(*static_cast<Script*>(object), field.name, value, field.what);
      }
      changed.push_back(entity);
   }
   if (changed.empty()) {
      throw std::runtime_error(std::format("'{0}' has no {1}. Add one first: add {0}:{1}", target.owner, component.name));
   }
   // Of the entities rather than of the target, which no longer names them if it was their name that
   // was set.
   return WriteValues(m_Scene, m_Components, changed, target, m_BaseDirectory);
}


void
SceneEditor::SetScriptValue(Script& script, const std::string_view name, const std::string& text, const std::string& what) {
   // The type of the value is saved with it. The class says what it should be; without the class,
   // because the scripts are not built, a value that is already there does.
   const ScriptClassDescription* const scriptClass = FindScriptClass(m_Lookup, script.ClassName);
   const ScriptFieldDescription* description = nullptr;
   ScriptFieldTag tag;
   if (scriptClass != nullptr) {
      description = scriptClass->FindField(name);
      if (description == nullptr) {
         std::string names;
         for (const ScriptFieldDescription& field : scriptClass->fields) {
            names += std::format("{}{}", names.empty() ? "" : ", ", field.name);
         }
         throw std::runtime_error(std::format("{} exposes no field '{}', only: {}", scriptClass->name, name, names));
      }
      tag = {.type = description->type, .isList = description->isList};
   } else {
      const auto entries = ReadScriptFields(script.Fields);
      const auto entry = std::ranges::find(*entries, name, &ScriptFieldEntry::name);
      const std::optional<ScriptFieldTag> saved = entry != entries->end() ? ParseScriptFieldTag(entry->tag) : std::nullopt;
      if (!saved) {
         throw std::runtime_error(m_Lookup.getScriptClasses() != nullptr ? std::format("the project's scripts have no class '{}'", script.ClassName) : std::format("the type of '{}' is not known, as the project's scripts are not built. --build builds them", what));
      }
      tag = *saved;
   }

   const bool isNone = text.empty() || text == "none";
   // With doubles, which a C# field may hold, rather than the floats of the engine's Json.
   nlohmann::ordered_json value;
   if (!tag.isList && (tag.type == ScriptFieldType::String || tag.type == ScriptFieldType::Enum)) {
      value = text;
   } else if (!tag.isList && IsScriptEntityType(tag.type)) {
      value = isNone ? std::string() : std::format("{}", m_Scene.Get<const Id>(FindOneEntity(m_Scene, text)));
   } else if (!tag.isList && IsScriptAssetFieldType(tag.type)) {
      value = isNone ? std::string() : std::format("{}", ResolveAsset(m_Lookup, text, GetAssetTypeName(GetScriptAssetFieldType(tag.type))).id);
   } else {
      value = nlohmann::ordered_json::parse(text, nullptr, false);
      if (value.is_discarded()) {
         // As ParseLooseJson.
         value = nlohmann::ordered_json::parse(std::format("[{}]", text), nullptr, false);
      }
   }

   const std::string tagText = MakeScriptFieldTag(tag.type, tag.isList);
   std::optional<std::vector<ScriptFieldEntry>> entries;
   if (!value.is_discarded()) {
      const nlohmann::ordered_json fields = {{std::string(name), {{"type", tagText}, {"value", value}}}};
      entries = ReadScriptFields(fields.dump());
   }
   if (!entries || !entries->front().value || (description != nullptr && !description->Accepts(entries->front()))) {
      std::string choices;
      if (description != nullptr) {
         for (const std::string& enumValue : description->enumValues) {
            choices += std::format("{}{}", choices.empty() ? ": one of " : ", ", enumValue);
         }
      }
      throw std::runtime_error(std::format("'{}' is a {}, which '{}' is not{}", what, tagText, text, choices));
   }
   script.Fields = SetScriptField(script.Fields, name, *entries->front().value);
}


std::size_t
SceneEditor::Remove(const ContentTarget& target) {
   if (target.member.empty()) {
      const std::vector<Entity> entities = FindEntitiesToEdit(target.owner);
      std::size_t count = 0;
      for (const Entity entity : entities) {
         // One below another that has gone already went with it.
         if (m_Scene.IsValid(entity)) {
            m_Scene.DestroyEntity(entity);
            ++count;
         }
      }
      return count;
   }

   const ComponentDescription& component = FindComponent(m_Components, target.GetFirst());
   RequireEditable(component);
   std::optional<FieldPath> field;
   if (!target.GetRest().empty()) {
      field = FindFieldPath(component, target);
   } else if (component.isCore) {
      throw std::runtime_error(std::format("every entity has a {}, so it cannot be removed", component.name));
   }

   Scene defaults(1);
   const Entity defaultEntity = defaults.CreateEntity();
   const void* const defaultObject = component.isCore ? component.tryGet(defaults, defaultEntity) : component.add(defaults, defaultEntity);
   std::size_t count = 0;
   for (const Entity entity : FindEntitiesToEdit(target.owner)) {
      void* const object = component.tryGet(m_Scene, entity);
      if (object == nullptr) {
         continue;
      }
      if (!field) {
         component.remove(m_Scene, entity);
      } else if (field->field != nullptr) {
         ResetFieldAt(*field->field, object, defaultObject, field->path, field->what, m_BaseDirectory);
      } else {
         Script& script = *static_cast<Script*>(object);
         if (!ReadScriptValue(script, field->name)) {
            throw std::runtime_error(std::format("'{}' has no value for '{}' to remove", target.owner, field->what));
         }
         script.Fields = RemoveScriptField(script.Fields, field->name);
      }
      ++count;
   }
   if (count == 0) {
      throw std::runtime_error(std::format("'{}' has no {}", target.owner, component.name));
   }
   return count;
}

}
