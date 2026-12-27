#pragma once

#include "Pikzel/Scene/Entity.h"

#include <string_view>
#include <unordered_set>

namespace Pikzel {

class Scene;

// What the hierarchy panel shows while something is typed into its search box.
struct HierarchySearchResult {
   // The entities whose names contain the text.
   std::unordered_set<Entity> matches;
   // Those and all of their ancestors, which are shown so that it can be seen where the matches are.
   std::unordered_set<Entity> shown;
};

// Finds the entities whose names contain text, ignoring case (of the letters A to Z). An entity with no
// name matches nothing.
HierarchySearchResult SearchHierarchy(const Scene& scene, std::string_view text);

}
