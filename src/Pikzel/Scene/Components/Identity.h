#pragma once

#include "Pikzel/Core/Id.h"

#include <string>

// Components that identify an entity: Id (in Core/Id.h), for code and saved data, and Name,
// for people.
//
// Id is a core component: every entity has one. Scene assigns Ids and keeps a map from Id to
// entity, so it hands out Id only as const.
namespace Pikzel {

// A human-readable name, for the editor and debugging. Optional: entities that nobody
// needs to identify by eye, such as projectiles, need not have one. Names need not be
// unique, and the engine itself never looks entities up by name; scripts may, as a convenience
// (Entity.FindByName in C#, see docs/Scripting.md).
struct Name {
   std::string Value;
};

}
