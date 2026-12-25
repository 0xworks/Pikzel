#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/GraphMigration.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace Pikzel {

namespace {

constexpr std::string_view s_FormatName = "Pikzel Graph";

// Increment when a change to the file's structure means older versions of the engine can no
// longer read files correctly, and add a step to MigrateDocument that brings older files up to
// date. Changes to a node type's saved form are versioned per node type instead
// (NodeDescription::version), and migrated.
//
//  1: the first version.
//  2: parameters renamed graph inputs: the root's "parameters" became "inputs", and the
//     "graph.parameter" node, whose property "parameter" became "input", became "graph.input".
//     The child graph interface nodes, which had been "graph.input" and "graph.output", became
//     "graph.interfaceInput" and "graph.interfaceOutput".
//  3: links' "conditions" (a state machine transition's list of conditions, all of which had
//     to hold) became "conditionGroups", a list of groups of conditions, any of which may hold.
constexpr int64_t s_FormatVersion = 3;

using PinRenames = std::vector<std::vector<std::pair<std::string, std::string>>>;


// --- Migrating ---

// Brings a version 1 graph, and the graphs nested in it, to version 2 (see s_FormatVersion).
// Works on the JSON before it is read, so that the reader only ever sees the current form.
void
MigrateFromVersion1(Json& graph, const bool isRoot) {
   if (!graph.is_object()) {
      return;
   }
   if (isRoot) {
      if (const auto parameters = graph.find("parameters"); parameters != graph.end()) {
         graph["inputs"] = std::move(*parameters);
         graph.erase("parameters");
      }
   }
   const auto nodes = graph.find("nodes");
   if (nodes == graph.end() || !nodes->is_array()) {
      return;
   }
   for (Json& node : *nodes) {
      if (!node.is_object()) {
         continue;
      }
      if (const auto type = node.find("type"); type != node.end() && type->is_string()) {
         const std::string name = type->get<std::string>();
         if (name == "graph.input") {
            *type = "graph.interfaceInput";
         } else if (name == "graph.output") {
            *type = "graph.interfaceOutput";
         } else if (name == "graph.parameter") {
            *type = "graph.input";
            if (const auto properties = node.find("properties"); properties != node.end() && properties->is_object() && properties->contains("parameter")) {
               (*properties)["input"] = std::move((*properties)["parameter"]);
               properties->erase("parameter");
            }
         }
      }
      if (const auto children = node.find("children"); children != node.end() && children->is_object()) {
         for (Json& child : *children) {
            MigrateFromVersion1(child, false);
         }
      }
   }
}


// Brings a version 2 graph, and the graphs nested in it, to version 3 (see s_FormatVersion): a
// link's list of conditions becomes the only group of its condition groups, which means the same.
void
MigrateFromVersion2(Json& graph) {
   if (!graph.is_object()) {
      return;
   }
   if (const auto links = graph.find("links"); links != graph.end() && links->is_array()) {
      for (Json& link : *links) {
         const auto properties = link.is_object() ? link.find("properties") : link.end();
         if (properties == link.end() || !properties->is_object()) {
            continue;
         }
         if (const auto conditions = properties->find("conditions"); conditions != properties->end()) {
            Json groups = Json::array();
            if (conditions->is_array() && !conditions->empty()) {
               groups.push_back(Json{{"conditions", std::move(*conditions)}});
            }
            properties->erase("conditions");
            (*properties)["conditionGroups"] = std::move(groups);
         }
      }
   }
   if (const auto nodes = graph.find("nodes"); nodes != graph.end() && nodes->is_array()) {
      for (Json& node : *nodes) {
         const auto children = node.is_object() ? node.find("children") : node.end();
         if (children != node.end() && children->is_object()) {
            for (Json& child : *children) {
               MigrateFromVersion2(child);
            }
         }
      }
   }
}


// Brings a document of an older format version to the current one, a version at a time.
void
MigrateDocument(Json& document, const int64_t version) {
   if (version < 2) {
      MigrateFromVersion1(document, true);
   }
   if (version < 3) {
      MigrateFromVersion2(document);
   }
}


// --- Writing ---

void
WarnReplacedNumber(const std::string_view owner, const std::string_view field) {
   PKZL_CORE_LOG_WARN("Graph file: '{}' of {} holds a value that cannot be saved, such as an infinite number, and is saved as the nearest that can", field, owner);
}


// The saved fields of object, by name, as described. An optional value that is absent is left
// out of the file, and reads back as absent, as in scene files. owner says whose fields they are,
// for warnings.
Json
WriteFields(const std::span<const FieldDescription> fields, const void* object, const std::string_view owner, const std::filesystem::path& baseDirectory) {
   Json json = Json::object();
   for (const FieldDescription& field : fields) {
      if (!field.settings.isSaved) {
         continue;
      }
      if (IsFieldValueAbsent(field, object)) {
         continue;
      }
      bool isReplaced = false;
      json[field.name] = WriteField(field, object, baseDirectory, &isReplaced);
      if (isReplaced) {
         WarnReplacedNumber(owner, field.name);
      }
   }
   return json;
}


Json
WritePinRef(const PinRef& pin) {
   return Json::array({static_cast<uint32_t>(pin.node), pin.pin});
}


Json
WriteGraphInput(const GraphInput& input, const NodeRegistry& registry, const std::filesystem::path& baseDirectory) {
   Json json = {{"name", input.name}, {"type", input.type}};
   bool isReplaced = false;
   if (const std::optional<FieldDescription> field = MakeGraphInputField(registry, input)) {
      json["default"] = WriteField(*field, &input.defaultValue, baseDirectory, &isReplaced);
   }
   // Hints are written only when set, as most graph inputs have none.
   if (input.min != 0.0f || input.max != 0.0f) {
      json["min"] = WriteFloat(input.min, &isReplaced);
      json["max"] = WriteFloat(input.max, &isReplaced);
   }
   if (isReplaced) {
      WarnReplacedNumber("the graph's inputs", input.name);
   }
   if (!input.unit.empty()) {
      json["unit"] = input.unit;
   }
   return json;
}


Json WriteGraph(const Graph& graph, const NodeRegistry& registry, const std::filesystem::path& baseDirectory, const bool isRoot);


Json
WriteNode(const Node& node, const NodeRegistry& registry, const std::filesystem::path& baseDirectory) {
   // A node this program could not read is written back exactly as it was read.
   if (node.unknownData) {
      return Json::parse(*node.unknownData);
   }

   Json json = {{"id", static_cast<uint32_t>(node.id)}, {"type", node.type}};
   const NodeDescription* description = registry.FindNode(node.type);
   if (description == nullptr) {
      // A node made in code with a type that is not registered. Its properties cannot be
      // written without a description; the id and type keep links to it valid.
      return json;
   }
   json["version"] = description->version;
   if (const void* properties = description->GetProperties(node.properties)) {
      if (Json fields = WriteFields(description->fields, properties, std::format("node {} ({})", node.id, node.type), baseDirectory); !fields.empty()) {
         json["properties"] = std::move(fields);
      }
   }
   if (!node.children.empty()) {
      Json children = Json::object();
      for (const ChildGraph& child : node.children) {
         children[child.slot] = WriteGraph(child.graph, registry, baseDirectory, false);
      }
      json["children"] = std::move(children);
   }
   return json;
}


// A child graph has the same form as the root, without the file's format and version, and
// without graph inputs, which only the root declares.
Json
WriteGraph(const Graph& graph, const NodeRegistry& registry, const std::filesystem::path& baseDirectory, const bool isRoot) {
   Json json = {{"kind", graph.GetKind()}};
   const GraphKindDescription* kind = registry.FindGraphKind(graph.GetKind());

   if (isRoot && kind != nullptr) {
      if (const void* properties = kind->GetGraphProperties(graph.GetProperties())) {
         json["properties"] = WriteFields(kind->graphFields, properties, "the graph", baseDirectory);
      }
   }

   if (isRoot && !graph.GetInputs().empty()) {
      Json inputs = Json::array();
      for (const GraphInput& input : graph.GetInputs()) {
         inputs.push_back(WriteGraphInput(input, registry, baseDirectory));
      }
      json["inputs"] = std::move(inputs);
   }

   Json nodes = Json::array();
   for (const Node& node : graph.GetNodes()) {
      nodes.push_back(WriteNode(node, registry, baseDirectory));
   }
   json["nodes"] = std::move(nodes);

   Json links = Json::array();
   for (const Link& link : graph.GetLinks()) {
      Json linkJson = {{"from", WritePinRef(link.from)}, {"to", WritePinRef(link.to)}};
      if (kind != nullptr) {
         if (const void* properties = kind->GetLinkProperties(link.properties)) {
            linkJson["properties"] = WriteFields(kind->linkFields, properties, std::format("the link from node {} to node {}", link.from.node, link.to.node), baseDirectory);
         }
      }
      links.push_back(std::move(linkJson));
   }
   json["links"] = std::move(links);

   // In node order rather than the map's, so that the file depends only on the graph.
   Json layout = Json::object();
   for (const Node& node : graph.GetNodes()) {
      if (const auto position = graph.GetLayout().positions.find(node.id); position != graph.GetLayout().positions.end()) {
         const auto& [x, y] = position->second;
         layout[std::format("{}", node.id)] = Json::array({WriteFloat(x), WriteFloat(y)});
      }
   }
   if (!layout.empty()) {
      json["layout"] = std::move(layout);
   }
   return json;
}


// --- Reading ---

PinRef
ReadPinRef(const Json& value, const std::string_view what) {
   if (!value.is_array() || value.size() != 2) {
      throw std::runtime_error(std::format("'{}' must be a node id and a pin name, such as [3, \"result\"]", what));
   }
   const uint32_t node = ReadUint32(value[0], what);
   return {.node = static_cast<NodeId>(node), .pin = ReadString(value[1], what)};
}


NodeId
ReadNodeId(const Json& value, const std::string_view what) {
   const uint32_t id = ReadUint32(value, what);
   if (id == 0) {
      throw std::runtime_error(std::format("'{}' is zero, which is not a valid node id", what));
   }
   return static_cast<NodeId>(id);
}


// Reads a graph and everything in it, collecting diagnostics as it goes. Errors that make the
// file unreadable are thrown, with the position of the node concerned added on the way out.
class GraphReader {
public:
   GraphReader(const NodeRegistry& registry, const GraphMigrations* migrations, const std::filesystem::path& baseDirectory, std::vector<Diagnostic>& diagnostics)
   : m_Registry(registry)
   , m_Migrations(migrations)
   , m_BaseDirectory(baseDirectory)
   , m_Diagnostics(diagnostics) {}

   Graph ReadGraph(const Json& json, const bool isRoot) {
      RequireObject(json, "graph");
      const auto kind = json.find("kind");
      if (kind == json.end()) {
         throw std::runtime_error("'kind' is missing");
      }
      Graph graph(ReadString(*kind, "kind"));

      for (const auto& [key, value] : json.items()) {
         if (key == "kind" || key == "nodes" || key == "links" || key == "layout") {
            continue;
         }
         if (isRoot && key == "inputs") {
            ReadGraphInputs(graph, value);
         } else if (isRoot && key == "properties") {
            ReadGraphProperties(graph, value);
         } else if (!(isRoot && (key == "format" || key == "version"))) {
            Warn(NodeId::Invalid, std::format("Skipped the unknown field '{}' of a graph", key));
         }
      }

      std::unordered_map<NodeId, PinRenames> renames;
      if (const auto nodes = json.find("nodes"); nodes != json.end()) {
         if (!nodes->is_array()) {
            throw std::runtime_error("'nodes' must be an array");
         }
         for (std::size_t i = 0; i < nodes->size(); ++i) {
            ReadNodeInto(graph, (*nodes)[i], i, renames);
         }
      }
      if (const auto links = json.find("links"); links != json.end()) {
         ReadLinks(graph, *links, renames);
      }
      if (const auto layout = json.find("layout"); layout != json.end()) {
         ReadLayout(graph, *layout);
      }
      return graph;
   }

private:
   void Warn(const NodeId node, std::string message) {
      Diagnostic diagnostic{.severity = DiagnosticSeverity::Warning, .path = m_Path, .message = std::move(message)};
      if (node != NodeId::Invalid) {
         diagnostic.path.push_back(node);
      }
      m_Diagnostics.push_back(std::move(diagnostic));
   }

   // A root graph's properties, if its kind declares them. Absent, they stay empty, which stands
   // for the kind's defaults (see Graph::GetProperties).
   void ReadGraphProperties(Graph& graph, const Json& json) {
      const GraphKindDescription* kind = m_Registry.FindGraphKind(graph.GetKind());
      if (kind == nullptr || kind->createGraphProperties == nullptr) {
         Warn(NodeId::Invalid, std::format("Skipped the properties of the graph, as '{}' graphs have none", graph.GetKind()));
         return;
      }
      RequireObject(json, "properties");
      graph.GetProperties() = kind->createGraphProperties();
      ReadFields(NodeId::Invalid, kind->graphFields, json, kind->GetGraphProperties(graph.GetProperties()), "graph");
   }

   void ReadGraphInputs(Graph& graph, const Json& json) {
      if (!json.is_array()) {
         throw std::runtime_error("'inputs' must be an array");
      }
      for (const Json& inputJson : json) {
         RequireObject(inputJson, "input");
         const auto name = inputJson.find("name");
         const auto type = inputJson.find("type");
         if (name == inputJson.end() || type == inputJson.end()) {
            throw std::runtime_error("a graph input needs a 'name' and a 'type'");
         }
         // Made with the default value of its type, which the saved default then replaces.
         GraphInput input = CreateGraphInput(m_Registry, ReadString(*name, "name"), ReadString(*type, "type"));
         const std::string what = std::format("graph input '{}'", input.name);
         for (const auto& [key, value] : inputJson.items()) {
            if (key == "name" || key == "type") {
               continue;
            }
            if (key == "min") {
               input.min = ReadFloat(value, what + ".min");
            } else if (key == "max") {
               input.max = ReadFloat(value, what + ".max");
            } else if (key == "unit") {
               input.unit = ReadString(value, what + ".unit");
            } else if (key != "default") {
               Warn(NodeId::Invalid, std::format("Skipped the unknown field '{}' of the graph input '{}'", key, input.name));
            }
         }
         // After the hints, which MakeGraphInputField reads.
         if (const auto defaultValue = inputJson.find("default"); defaultValue != inputJson.end()) {
            if (const std::optional<FieldDescription> field = MakeGraphInputField(m_Registry, input)) {
               ReadField(*field, *defaultValue, &input.defaultValue, what + ".default", m_BaseDirectory);
            } else {
               Warn(NodeId::Invalid, std::format("Skipped the default value of the graph input '{}', whose type '{}' has no value that can be saved", input.name, input.type));
            }
         }
         const std::string inputName = input.name;
         if (!graph.AddInput(std::move(input))) {
            throw std::runtime_error(std::format("the graph input '{}' is declared more than once", inputName));
         }
      }
   }

   // Adds the error's position in the file to anything thrown while reading the node, so that a
   // message says which node of which graph is wrong.
   void ReadNodeInto(Graph& graph, const Json& json, const std::size_t index, std::unordered_map<NodeId, PinRenames>& renames) {
      try {
         RequireObject(json, "node");
         PinRenames nodeRenames;
         Node node = ReadNode(json, nodeRenames);
         const NodeId id = node.id;
         if (!graph.InsertNode(std::move(node))) {
            throw std::runtime_error("its id is used by another node too");
         }
         if (!nodeRenames.empty()) {
            renames[id] = std::move(nodeRenames);
         }
      } catch (const std::exception& e) {
         // Named by its type and its place among the graph's nodes, as its id means nothing to
         // the author.
         std::string label = std::format("the node at position {} in the file", index + 1);
         if (const auto type = json.is_object() ? json.find("type") : json.end(); type != json.end() && type->is_string()) {
            const NodeDescription* description = m_Registry.FindNode(type->get<std::string>());
            label = std::format("the '{}' node at position {} in the file", description != nullptr ? description->label : type->get<std::string>(), index + 1);
         }
         throw std::runtime_error(std::format("{}: {}", label, e.what()));
      }
   }

   Node ReadNode(const Json& json, PinRenames& renames) {
      const auto idJson = json.find("id");
      const auto typeJson = json.find("type");
      if (idJson == json.end() || typeJson == json.end()) {
         throw std::runtime_error("a node needs an 'id' and a 'type'");
      }
      Node node{.id = ReadNodeId(*idJson, "id"), .type = ReadString(*typeJson, "type")};

      // A node this program cannot read is kept as it was saved, so that saving the graph again
      // writes it back unchanged.
      const NodeDescription* description = m_Registry.FindNode(node.type);
      const auto versionJson = json.find("version");
      const uint32_t version = versionJson != json.end() ? ReadUint32(*versionJson, "version") : 1;
      if (description == nullptr) {
         Warn(node.id, std::format("The node type '{}' is not registered. The node is kept as it was saved.", node.type));
         node.unknownData = json.dump();
         return node;
      }
      if (version > description->version) {
         Warn(node.id, std::format("The node was saved by version {} of '{}', which is newer than this program's ({}). The node is kept as it was saved.", version, node.type, description->version));
         node.unknownData = json.dump();
         return node;
      }

      Json properties = Json::object();
      if (const auto propertiesJson = json.find("properties"); propertiesJson != json.end()) {
         RequireObject(*propertiesJson, "properties");
         properties = *propertiesJson;
      }
      Migrate(node, version, *description, properties, renames);

      node.properties = description->create();
      ReadFields(node.id, description->fields, properties, description->GetProperties(node.properties), std::format("'{}' node", node.type));

      for (const auto& [key, value] : json.items()) {
         if (key == "children") {
            ReadChildren(node, value);
         } else if (key != "id" && key != "type" && key != "version" && key != "properties") {
            Warn(node.id, std::format("Skipped the unknown field '{}' of a node", key));
         }
      }
      return node;
   }

   // Brings a node's saved properties from the version it was saved at to its type's current
   // version, one version at a time.
   void Migrate(const Node& node, const uint32_t version, const NodeDescription& description, Json& properties, PinRenames& renames) {
      for (uint32_t from = version; from < description.version; ++from) {
         const NodeMigration migration = m_Migrations != nullptr ? m_Migrations->Find(node.type, from) : nullptr;
         if (migration == nullptr) {
            Warn(node.id, std::format("There is no migration of '{}' nodes from version {}. The node's properties are read as they are.", node.type, from));
            return;
         }
         NodeMigrationContext context{.properties = properties};
         migration(context);
         renames.push_back(std::move(context.renamedPins));
      }
   }

   // Reads the fields the descriptions know and warns about the rest. A field that is absent
   // keeps its default, unless it is required.
   void ReadFields(const NodeId node, const std::span<const FieldDescription> fields, const Json& json, void* object, const std::string_view owner) {
      for (const auto& [key, value] : json.items()) {
         const auto field = std::ranges::find(fields, key, &FieldDescription::name);
         if (field == fields.end() || !field->settings.isSaved) {
            Warn(node, std::format("Skipped the unknown property '{}' of a {}", key, owner));
            continue;
         }
         ReadField(*field, value, object, std::format("properties.{}", key), m_BaseDirectory);
      }
      for (const FieldDescription& field : fields) {
         if (field.settings.isRequired && !json.contains(field.name)) {
            throw std::runtime_error(std::format("'properties.{}' is missing", field.name));
         }
      }
   }

   void ReadChildren(Node& node, const Json& json) {
      RequireObject(json, "children");
      m_Path.push_back(node.id);
      for (const auto& [slot, childJson] : json.items()) {
         try {
            node.children.push_back(ChildGraph{.slot = slot, .graph = ReadGraph(childJson, false)});
         } catch (const std::exception& e) {
            m_Path.pop_back();
            throw std::runtime_error(std::format("child graph '{}': {}", slot, e.what()));
         }
      }
      m_Path.pop_back();
   }

   void ReadLinks(Graph& graph, const Json& json, const std::unordered_map<NodeId, PinRenames>& renames) {
      if (!json.is_array()) {
         throw std::runtime_error("'links' must be an array");
      }
      const GraphKindDescription* kind = m_Registry.FindGraphKind(graph.GetKind());
      for (std::size_t i = 0; i < json.size(); ++i) {
         const Json& linkJson = json[i];
         try {
            RequireObject(linkJson, "link");
            const auto from = linkJson.find("from");
            const auto to = linkJson.find("to");
            if (from == linkJson.end() || to == linkJson.end()) {
               throw std::runtime_error("a link needs 'from' and 'to'");
            }
            Link link{.from = ReadPinRef(*from, "from"), .to = ReadPinRef(*to, "to")};
            ApplyRenames(link.from, renames);
            ApplyRenames(link.to, renames);
            for (const PinRef& end : {link.from, link.to}) {
               if (graph.FindNode(end.node) == nullptr) {
                  throw std::runtime_error("it joins a node that is not in the graph");
               }
            }

            // Links in graphs whose kind declares link properties always have them, with their
            // defaults where the file has none.
            if (kind != nullptr && kind->createLinkProperties != nullptr) {
               link.properties = kind->createLinkProperties();
            }
            if (const auto properties = linkJson.find("properties"); properties != linkJson.end()) {
               if (link.properties.has_value()) {
                  RequireObject(*properties, "properties");
                  ReadFields(NodeId::Invalid, kind->linkFields, *properties, kind->GetLinkProperties(link.properties), "link");
               } else {
                  Warn(NodeId::Invalid, std::format("Skipped the properties of a link, as links in '{}' graphs have none", graph.GetKind()));
               }
            }
            if (!graph.AddLink(std::move(link))) {
               Warn(NodeId::Invalid, std::format("Skipped the link at position {} in the file, which joins pins already linked, or a pin with no name", i + 1));
            }
         } catch (const std::exception& e) {
            throw std::runtime_error(std::format("the link at position {} in the file: {}", i + 1, e.what()));
         }
      }
   }

   // Each migration renames the pin the one before it left, so a pin renamed A to B, then B to C, is
   // now C. Within one migration, every rename is from the old version's names, so a pin is renamed
   // at most once: that is what lets a migration swap two names.
   static void ApplyRenames(PinRef& pin, const std::unordered_map<NodeId, PinRenames>& renames) {
      const auto nodeRenames = renames.find(pin.node);
      if (nodeRenames == renames.end()) {
         return;
      }
      for (const auto& migrationRenames : nodeRenames->second) {
         const auto rename = std::ranges::find(migrationRenames, pin.pin, &std::pair<std::string, std::string>::first);
         if (rename != migrationRenames.end()) {
            pin.pin = rename->second;
         }
      }
   }

   void ReadLayout(Graph& graph, const Json& json) {
      RequireObject(json, "layout");
      for (const auto& [key, value] : json.items()) {
         uint32_t id = 0;
         const auto [last, error] = std::from_chars(key.data(), key.data() + key.size(), id);
         if (error != std::errc{} || last != key.data() + key.size() || graph.FindNode(static_cast<NodeId>(id)) == nullptr) {
            Warn(NodeId::Invalid, "Skipped a layout position for a node that is not in the graph");
            continue;
         }
         const std::string what = "a node's layout position";
         if (!value.is_array() || value.size() != 2) {
            throw std::runtime_error(std::format("'{}' must be an array of 2 numbers", what));
         }
         graph.GetLayout().positions[static_cast<NodeId>(id)] = {ReadFloat(value[0], what), ReadFloat(value[1], what)};
      }
   }

   const NodeRegistry& m_Registry;
   const GraphMigrations* m_Migrations;
   const std::filesystem::path& m_BaseDirectory;
   std::vector<Diagnostic>& m_Diagnostics;
   // The ids of the nodes owning the graph being read, for diagnostics.
   std::vector<NodeId> m_Path;
};

}


std::string
SerializeGraph(const Graph& graph, const NodeRegistry& registry, const std::filesystem::path& baseDirectory) {
   Json document = {{"format", s_FormatName}, {"version", s_FormatVersion}};
   for (auto& [key, value] : WriteGraph(graph, registry, baseDirectory, true).items()) {
      document[key] = std::move(value);
   }
   // Three spaces, as in the engine's source, and a final newline, as in scene files.
   return document.dump(3) + "\n";
}


Graph
DeserializeGraph(const std::string_view text, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics, const std::filesystem::path& baseDirectory, const GraphMigrations* migrations) {
   Json document;
   try {
      document = Json::parse(text);
   } catch (const Json::parse_error& e) {
      throw std::runtime_error(std::format("not valid JSON: {}", e.what()));
   }

   const auto format = document.is_object() ? document.find("format") : document.end();
   if (format == document.end() || !format->is_string() || format->get_ref<const std::string&>() != s_FormatName) {
      throw std::runtime_error(std::format("not a graph file (expected \"format\": \"{}\")", s_FormatName));
   }
   const auto version = document.find("version");
   if (version == document.end() || !version->is_number_integer() || version->get<int64_t>() < 1) {
      throw std::runtime_error("'version' must be a whole number of at least 1");
   }
   if (version->get<int64_t>() > s_FormatVersion) {
      throw std::runtime_error(std::format("the file is version {}, but this version of the engine reads graph files up to version {}", version->get<int64_t>(), s_FormatVersion));
   }

   MigrateDocument(document, version->get<int64_t>());

   // Built locally and returned only if everything succeeds, so that an invalid file leaves
   // nothing half-loaded behind.
   GraphReader reader(registry, migrations, baseDirectory, diagnostics);
   return reader.ReadGraph(document, true);
}


void
SaveGraph(const Graph& graph, const NodeRegistry& registry, const std::filesystem::path& path) {
   const std::string text = SerializeGraph(graph, registry, path.parent_path());
   Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
}


Graph
LoadGraph(const std::filesystem::path& path, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics, const GraphMigrations* migrations) {
   const std::vector<std::byte> contents = Filesystem::ReadBinaryFile(path);
   const std::string_view text(reinterpret_cast<const char*>(contents.data()), contents.size());
   try {
      return DeserializeGraph(text, registry, diagnostics, path.parent_path(), migrations);
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to load graph '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}

}
