#include "PikzelEd/EditorContext.h"
#include "Pikzel/Scene/Scene.h"

namespace Pikzel {

std::string
GetEntityLabel(const Scene& scene, const Entity entity) {
   const Name* name = scene.TryGet<Name>(entity);
   return name != nullptr && !name->Value.empty() ? name->Value : std::string(UnnamedEntityLabel);
}

}
