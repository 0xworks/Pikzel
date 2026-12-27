#include "PikzelEd/HierarchySearch.h"
#include "Pikzel/Scene/Scene.h"

#include <algorithm>

namespace Pikzel {

namespace {

char
ToLower(const char character) {
   return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}


bool
ContainsIgnoringCase(const std::string_view text, const std::string_view searched) {
   return !std::ranges::search(text, searched, {}, ToLower, ToLower).empty();
}

}


HierarchySearchResult
SearchHierarchy(const Scene& scene, const std::string_view text) {
   HierarchySearchResult result;
   if (text.empty()) {
      return result;
   }
   scene.Each<const Name>([&](const Entity entity, const Name& name) {
      if (!ContainsIgnoringCase(name.Value, text)) {
         return;
      }
      result.matches.insert(entity);
      // Once an ancestor is there already, so are those above it.
      for (Entity current = entity; !current.IsNull() && result.shown.insert(current).second; current = scene.GetParent(current)) {
      }
   });
   return result;
}

}
