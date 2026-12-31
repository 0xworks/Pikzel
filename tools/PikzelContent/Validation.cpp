#include "PikzelContent/Validation.h"
#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/EntityReferences.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneMigration.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "PikzelAssetPipeline/MaterialFile.h"
#include "PikzelContent/ContentLookup.h"
#include "PikzelContent/FieldPath.h"
#include "PikzelContent/MaterialContent.h"

#include <algorithm>
#include <exception>
#include <format>
#include <optional>
#include <utility>
#include <variant>

namespace Pikzel {

namespace {

// Whatever is wrong with a file's JSON is found and reported by the loader, so these return null for
// anything that is not there or not of the type wanted.
const Json*
FindMember(const Json& json, const std::string_view key) {
   if (!json.is_object()) {
      return nullptr;
   }
   const auto found = json.find(key);
   return found != json.end() ? &*found : nullptr;
}


const std::string*
FindText(const Json& json, const std::string_view key) {
   const Json* const member = FindMember(json, key);
   return member != nullptr ? member->get_ptr<const std::string*>() : nullptr;
}


std::string
DescribeEntity(const Json& entity, const std::size_t index) {
   const std::string* const id = FindText(entity, "id");
   const Json* const components = FindMember(entity, "components");
   const Json* const nameComponent = components != nullptr ? FindMember(*components, "Name") : nullptr;
   const std::string* const name = nameComponent != nullptr ? FindText(*nameComponent, "value") : nullptr;
   const std::string idText = id != nullptr ? *id : std::format("entity {}", index);
   return name != nullptr && !name->empty() ? std::format("'{}' ({})", *name, idText) : idText;
}


// The file as the loader reads it: one of an older version is upgraded, so that it is not reported for
// fields that loading it renames. Discarded if it is not JSON.
Json
ParseScene(const std::string_view text) {
   Json document = Json::parse(text, nullptr, false);
   MigrateScene(document);
   return document;
}


// Calls visit with each entity of a scene file and a description of it.
template<typename Visit>
void
ForEachEntity(const Json& document, Visit&& visit) {
   const Json* const entities = FindMember(document, "entities");
   if (entities == nullptr || !entities->is_array()) {
      return;
   }
   for (std::size_t i = 0; i < entities->size(); ++i) {
      visit((*entities)[i], DescribeEntity((*entities)[i], i));
   }
}


// Calls visit with each component of an entity whose type is registered.
template<typename Visit>
void
ForEachComponent(const Json& entity, const ComponentRegistry& registry, Visit&& visit) {
   const Json* const components = FindMember(entity, "components");
   if (components == nullptr || !components->is_object()) {
      return;
   }
   for (const auto& [name, value] : components->items()) {
      if (const ComponentDescription* component = registry.Find(name); component != nullptr && value.is_object()) {
         visit(*component, value);
      }
   }
}


// scratch is a scene to read into: a component of its own there, a field at a time, so that every
// field that cannot be read is found, rather than the first.
void
FindComponentLosses(Scene& scratch, const ComponentDescription& component, const Json& json, const std::filesystem::path& baseDirectory, const std::string& where, std::vector<ContentProblem>& problems) {
   const Entity entity = scratch.CreateEntity();
   void* const object = component.isCore ? component.tryGet(scratch, entity) : component.add(scratch, entity);
   for (const auto& [key, value] : json.items()) {
      const std::string what = std::format("{}.{}", component.name, key);
      const FieldDescription* const field = component.FindField(key);
      if (field == nullptr || !field->settings.isSaved) {
         problems.push_back({.where = where, .message = std::format("there is no field '{}'. {} has: {}", what, component.name, ListFieldNames(component.fields))});
         continue;
      }
      try {
         ReadField(*field, value, object, what, baseDirectory);
      } catch (const std::exception& e) {
         problems.push_back({.where = where, .message = e.what()});
         continue;
      }
      for (const std::string& unknown : FindUnknownKeys(*field, value, what)) {
         problems.push_back({.where = where, .message = std::format("there is no field '{}'", unknown)});
      }
   }
   for (const FieldDescription& field : component.fields) {
      if (field.settings.isRequired && !json.contains(field.name)) {
         problems.push_back({.where = where, .message = std::format("'{}.{}' is missing", component.name, field.name)});
      }
   }
   scratch.DestroyEntity(entity);
}


void
CheckAsset(const AssetId id, const std::string_view type, const std::string& what, const std::string& where, const ContentLookup& lookup, std::vector<ContentProblem>& problems) {
   if (id.IsNull()) {
      return;
   }
   const ContentAsset* const asset = FindContentAsset(lookup, id);
   if (asset == nullptr) {
      problems.push_back({.where = where, .message = std::format("'{}' refers to asset {}, which the project does not have", what, id)});
   } else if (!type.empty() && GetAssetTypeName(asset->type) != type) {
      problems.push_back({.where = where, .message = std::format("'{}' refers to '{}', which is a {}, not a {}", what, GetAssetReference(*asset), GetAssetTypeName(asset->type), type)});
   }
}


// Checks the assets a saved value of the field refers to, in the elements of lists too.
void
CheckAssets(const FieldDescription& field, const std::string_view type, const Json& value, const std::string& what, const std::string& where, const ContentLookup& lookup, std::vector<ContentProblem>& problems) {
   const auto check = [&](const Json& id, const std::string& idWhat) {
      const std::string* const text = id.get_ptr<const std::string*>();
      if (const std::optional<Guid> guid = text != nullptr ? ParseGuid(*text) : std::nullopt) {
         CheckAsset(*guid, type, idWhat, where, lookup, problems);
      }
   };
   if (field.type == FieldType::List && value.is_array()) {
      for (std::size_t i = 0; i < value.size(); ++i) {
         for (const FieldDescription& elementField : field.elementFields) {
            if (const Json* const elementValue = FindMember(value[i], elementField.name)) {
               CheckAssets(elementField, elementField.settings.assetType, *elementValue, std::format("{}[{}].{}", what, i, elementField.name), where, lookup, problems);
            }
         }
      }
   } else if (field.settings.hint == FieldHint::Asset && field.type == FieldType::GuidMap && value.is_object()) {
      for (const auto& [name, id] : value.items()) {
         check(id, std::format("{}.{}", what, name));
      }
   } else if (field.settings.hint == FieldHint::Asset) {
      check(value, what);
   }
}


void
CheckScript(const Json& script, const std::string& where, const ContentLookup& lookup, std::vector<ContentProblem>& problems) {
   const std::string* const className = FindText(script, "className");
   const ScriptClassDescription* scriptClass = nullptr;
   if (lookup.getScriptClasses() != nullptr) {
      if (className == nullptr || className->empty()) {
         problems.push_back({.isError = false, .where = where, .message = "'Script.className' is empty, so the script does nothing"});
      } else {
         scriptClass = FindScriptClass(lookup, *className);
         if (scriptClass == nullptr) {
            problems.push_back({.where = where, .message = std::format("'Script.className': the project's scripts have no class '{}'", *className)});
         }
      }
   }

   const Json* const fields = FindMember(script, "fields");
   if (fields == nullptr) {
      return;
   }
   const auto entries = ReadScriptFields(fields->dump());
   if (!entries) {
      return;
   }
   for (const ScriptFieldEntry& entry : *entries) {
      const std::string what = std::format("Script.{}", entry.name);
      if (scriptClass != nullptr) {
         const ScriptFieldDescription* const field = scriptClass->FindField(entry.name);
         if (field == nullptr) {
            problems.push_back({.where = where, .message = std::format("'{}' has a value, but {} exposes no such field", what, scriptClass->name)});
            continue;
         }
         if (!field->Accepts(entry)) {
            problems.push_back({.where = where, .message = std::format("'{}' is a {}, and does not take the value {} of type '{}'", what, MakeScriptFieldTag(field->type, field->isList), entry.text, entry.tag)});
            continue;
         }
      }
      if (!entry.value) {
         problems.push_back({.where = where, .message = std::format("'{}' cannot be read as a '{}': {}", what, entry.tag, entry.text)});
         continue;
      }
      if (IsScriptAssetFieldType(entry.value->type)) {
         const std::string_view type = GetAssetTypeName(GetScriptAssetFieldType(entry.value->type));
         const std::vector<ScriptValue> values = entry.value->isList ? entry.value->items : std::vector{entry.value->value};
         for (const ScriptValue& value : values) {
            CheckAsset(std::get<Guid>(value), type, what, where, lookup, problems);
         }
      }
   }
}


void
CheckFields(const std::vector<FieldDescription>& fields, const void* object, const std::string& where, const ContentLookup& lookup, std::vector<ContentProblem>& problems) {
   if (object == nullptr) {
      return;
   }
   for (const FieldDescription& field : fields) {
      if (field.settings.isSaved && !IsFieldValueAbsent(field, object)) {
         CheckAssets(field, field.settings.assetType, WriteField(field, object, {}), std::string(field.name), where, lookup, problems);
      }
   }
}


void
CheckGraphAssets(const Graph& graph, const std::string& path, const NodeRegistry& nodes, const ContentLookup& lookup, std::vector<ContentProblem>& problems) {
   for (const Node& node : graph.GetNodes()) {
      const NodeDescription* const description = nodes.FindNode(node.type);
      if (description == nullptr || node.unknownData) {
         continue;
      }
      const std::string nodePath = std::format("{}{}", path, GetNodeTitle(node, *description));
      CheckFields(description->fields, description->GetProperties(node.properties), std::format("'{}' (node {})", nodePath, node.id), lookup, problems);
      for (const ChildGraph& child : node.children) {
         CheckGraphAssets(child.graph, nodePath + "/", nodes, lookup, problems);
      }
   }
}

}


std::vector<ContentProblem>
FindSceneLosses(const std::string_view text, const ComponentRegistry& components, const std::filesystem::path& baseDirectory) {
   std::vector<ContentProblem> problems;
   const Json document = ParseScene(text);
   Scene scratch(1);
   ForEachEntity(document, [&](const Json& entity, const std::string& where) {
      if (!entity.is_object()) {
         return;
      }
      for (const auto& [key, value] : entity.items()) {
         if (key != "id" && key != "parent" && key != "components") {
            problems.push_back({.where = where, .message = std::format("an entity has no '{}', only id, parent and components", key)});
         }
      }
      if (const Json* const json = FindMember(entity, "components"); json != nullptr && json->is_object()) {
         for (const auto& [name, value] : json->items()) {
            if (components.Find(name) == nullptr) {
               problems.push_back({.where = where, .message = std::format("there is no component '{}' (the describe command lists them)", name)});
            }
         }
      }
      ForEachComponent(entity, components, [&](const ComponentDescription& component, const Json& json) {
         FindComponentLosses(scratch, component, json, baseDirectory, where, problems);
      });
   });

   // What is left is for the loader to find: whether this is a scene file at all, and whether its ids
   // and parents make sense. It stops at the first error, which may be one of those above, so only
   // what it says of a file with none is new.
   if (problems.empty()) {
      const Log::Capture capture;
      try {
         DeserializeScene(text, components, baseDirectory);
      } catch (const std::exception& e) {
         problems.push_back({.message = e.what()});
      }
   }
   return problems;
}


std::vector<ContentProblem>
ValidateScene(const std::string_view text, const bool isPrefab, const ComponentRegistry& components, const ContentLookup& lookup, const std::filesystem::path& baseDirectory) {
   std::vector<ContentProblem> problems = FindSceneLosses(text, components, baseDirectory);

   const Json document = ParseScene(text);
   ForEachEntity(document, [&](const Json& entity, const std::string& where) {
      ForEachComponent(entity, components, [&](const ComponentDescription& component, const Json& json) {
         for (const FieldDescription& field : component.fields) {
            if (const Json* const value = FindMember(json, field.name)) {
               CheckAssets(field, GetWantedAssetType(component.name, field), *value, std::format("{}.{}", component.name, field.name), where, lookup, problems);
            }
         }
         if (component.name == "Script") {
            CheckScript(json, where, lookup, problems);
         }
      });
   });

   try {
      // Its warnings are the problems found here.
      const Log::Capture capture;
      const Scene scene = DeserializeScene(text, components, baseDirectory);
      for (const UnresolvedEntityReference& reference : FindUnresolvedEntityReferences(scene, components)) {
         const Name* const name = scene.TryGet<const Name>(reference.entity);
         const Id id = scene.Get<const Id>(reference.entity);
         problems.push_back({.where = name != nullptr ? std::format("'{}' ({})", name->Value, id) : std::format("{}", id), .message = std::format("'{}' refers to entity {}, which is not in the file", reference.component, reference.target)});
      }
      if (isPrefab) {
         GetPrefabRoot(scene);
      }
   } catch (const std::exception& e) {
      // Already reported, unless it is about the prefab's root.
      if (problems.empty()) {
         problems.push_back({.message = e.what()});
      }
   }
   return problems;
}


std::vector<ContentProblem>
ValidateGraphText(const std::string_view text, const NodeRegistry& nodes, const ContentLookup& lookup, const std::filesystem::path& baseDirectory) {
   std::vector<ContentProblem> problems;
   try {
      std::vector<Diagnostic> diagnostics;
      const Graph graph = DeserializeGraph(text, nodes, diagnostics, baseDirectory);
      // The loader's warnings are of what it could not use, such as a property that a node does not
      // have, so here they are errors.
      for (const Diagnostic& diagnostic : diagnostics) {
         problems.push_back({.message = FormatDiagnostic(diagnostic, graph, nodes)});
      }
      diagnostics.clear();
      CompileAnimationGraph(graph, nodes, diagnostics);
      for (const Diagnostic& diagnostic : diagnostics) {
         problems.push_back({.isError = diagnostic.severity == DiagnosticSeverity::Error, .message = FormatDiagnostic(diagnostic, graph, nodes)});
      }
      if (const GraphKindDescription* const kind = nodes.FindGraphKind(graph.GetKind())) {
         CheckFields(kind->graphFields, kind->GetGraphProperties(graph.GetProperties()), {}, lookup, problems);
      }
      for (const GraphInput& input : graph.GetInputs()) {
         if (const std::optional<FieldDescription> field = MakeGraphInputField(nodes, input)) {
            CheckAssets(*field, field->settings.assetType, WriteField(*field, &input.defaultValue, {}), std::format("inputs:{}", input.name), {}, lookup, problems);
         }
      }
      CheckGraphAssets(graph, {}, nodes, lookup, problems);
   } catch (const std::exception& e) {
      problems.push_back({.message = e.what()});
   }
   return problems;
}


std::vector<ContentProblem>
ValidateMaterialText(const std::string_view text, const ContentLookup& lookup) {
   std::vector<ContentProblem> problems;
   const Json file = Json::parse(text, nullptr, false);
   // The loader stops at the first thing wrong, so it is given the fields one at a time.
   Json single = Json::object();
   for (const std::string_view key : {"format", "version"}) {
      if (const Json* const value = FindMember(file, key)) {
         single[std::string(key)] = *value;
      }
   }
   try {
      ParseMaterialSource(file.is_discarded() ? std::string(text) : single.dump());
   } catch (const std::exception& e) {
      problems.push_back({.message = e.what()});
      return problems;
   }
   for (const std::string& unknown : FindUnknownMaterialFields(file)) {
      problems.push_back({.message = std::format("there is no field '{}'", unknown)});
   }
   for (const MaterialFieldDescription& field : DescribeMaterialFields()) {
      const Json* const value = FindMember(file, field.name);
      if (value == nullptr) {
         continue;
      }
      Json document = single;
      document[field.name] = *value;
      try {
         ParseMaterialSource(document.dump());
      } catch (const std::exception& e) {
         problems.push_back({.message = e.what()});
         continue;
      }
      if (field.type == MaterialFieldType::Texture) {
         CheckAsset(ParseGuid(value->get<std::string>()).value_or(AssetId{}), GetAssetTypeName(AssetType::Texture), field.name, {}, lookup, problems);
      }
   }
   return problems;
}

}
