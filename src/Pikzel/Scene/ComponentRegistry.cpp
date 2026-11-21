#include "Pikzel/Scene/ComponentRegistry.h"

#include <algorithm>

namespace Pikzel {

const FieldDescription*
ComponentDescription::FindField(const std::string_view fieldName) const {
   for (const FieldDescription& field : fields) {
      if (field.name == fieldName) {
         return &field;
      }
   }
   return nullptr;
}


const ComponentDescription*
ComponentRegistry::Find(const std::string_view name) const {
   for (const ComponentDescription& component : m_Components) {
      if (component.name == name || std::ranges::contains(component.formerNames, name)) {
         return &component;
      }
   }
   return nullptr;
}


const ComponentDescription*
ComponentRegistry::Find(const std::type_index type) const {
   for (const ComponentDescription& component : m_Components) {
      if (component.type == type) {
         return &component;
      }
   }
   return nullptr;
}

}
