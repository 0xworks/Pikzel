#include "Pikzel/Graph/GraphMigration.h"
#include "Pikzel/Core/Assert.h"


namespace Pikzel {

void
NodeMigrationContext::RenameProperty(const std::string_view from, const std::string& to) {
   const auto property = properties.find(from);
   if (property == properties.end()) {
      return;
   }
   Json value = std::move(*property);
   properties.erase(property);
   properties[to] = std::move(value);
}


void
NodeMigrationContext::RenamePin(std::string from, std::string to) {
   renamedPins.emplace_back(std::move(from), std::move(to));
}


void
GraphMigrations::Add(const std::string_view type, const uint32_t fromVersion, const NodeMigration migration) {
   PKZL_CORE_ASSERT(Find(type, fromVersion) == nullptr, "A migration of this node type from this version is already registered");
   m_Migrations.push_back({.type = type, .fromVersion = fromVersion, .migration = migration});
}


NodeMigration
GraphMigrations::Find(const std::string_view type, const uint32_t fromVersion) const {
   for (const Entry& entry : m_Migrations) {
      if (entry.type == type && entry.fromVersion == fromVersion) {
         return entry.migration;
      }
   }
   return nullptr;
}

}
