#include "Pikzel/Scene/Entity.h"

#include <entt/entity/entity.hpp>

namespace Pikzel {

uint32_t Entity::GetIndex() const {
   return static_cast<uint32_t>(entt::to_entity(static_cast<entt::entity>(m_Handle)));
}


uint32_t Entity::GetVersion() const {
   return static_cast<uint32_t>(entt::to_version(static_cast<entt::entity>(m_Handle)));
}

}
