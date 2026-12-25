#pragma once

#include "Pikzel/Core/FieldSerialization.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Upgrading nodes saved by older versions of their node types, as graphs are loaded.
//
// A node type's description has a version (NodeSettings::version), saved with every node. When
// the saved form of a node type changes (a property is renamed, a pin is renamed, one property
// is split into two), its version is incremented, and a migration is registered that rewrites
// a node saved at the old version into the new form:
//
//    migrations.Add("anim.blend2", 1, [](NodeMigrationContext& context) {
//       context.RenameProperty("alpha", "weight");
//       context.RenamePin("alpha", "weight");
//    });
//
// Migrations run once, on loading, before the node's properties are read, and in sequence: a
// node saved at version 1 of a type now at version 3 goes through the migrations from 1 and
// from 2. The loaded graph is then in the current form, and saving it writes the current
// version. Old forms are never kept alive in the loaded graph, through compatibility nodes or
// otherwise; see docs/NodeGraph.md.
//
// Migrations work on the saved JSON, which is the only place the old form exists. That keeps
// JSON types out of the graph model's headers, but means code that registers migrations needs
// nlohmann/json, which programs linking the engine do not get by default: they link
// nlohmann_json::nlohmann_json themselves (see FieldSerialization.h).
namespace Pikzel {

// What a migration works on: one node's saved properties, and the pins it renames.
struct NodeMigrationContext {
   // The node's saved properties object, keyed by field name, to rewrite in place.
   Json& properties;
   // Pins the migration renamed, from old name to new. The loader updates the links to and from
   // the node to match. Every old name is one from before the migration, so two pins can swap names.
   std::vector<std::pair<std::string, std::string>> renamedPins;

   // Renames a saved property, if the node has it.
   void RenameProperty(std::string_view from, const std::string& to);
   void RenamePin(std::string from, std::string to);
};

// Upgrades one node from the version it was registered for to the next.
using NodeMigration = void (*)(NodeMigrationContext& context);

// The migrations a program knows, passed to LoadGraph. Like the NodeRegistry, it is filled at
// startup by whoever registers the node types, and only read afterwards.
class GraphMigrations {
public:
   // Registers migration as the way to upgrade nodes of type from fromVersion to fromVersion + 1.
   // type must outlive this object: normally it is a string literal.
   void Add(std::string_view type, uint32_t fromVersion, NodeMigration migration);

   // The migration from fromVersion, or null if there is none.
   NodeMigration Find(std::string_view type, uint32_t fromVersion) const;

private:
   struct Entry {
      std::string_view type;
      uint32_t fromVersion = 0;
      NodeMigration migration = nullptr;
   };
   std::vector<Entry> m_Migrations;
};

}
