#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/HierarchySearch.h"

#include <catch2/catch_test_macros.hpp>

#include <unordered_set>

namespace pk = Pikzel;

using Entities = std::unordered_set<pk::Entity>;


TEST_CASE("Searching the hierarchy finds names containing the text, whatever its case", "[Editor][Search]") {
   pk::Scene scene(1);
   const pk::Entity lamp = scene.CreateEntity("Street Lamp");
   const pk::Entity lampshade = scene.CreateEntity("LAMPSHADE");
   const pk::Entity house = scene.CreateEntity("House");
   scene.CreateEntity();

   CHECK(pk::SearchHierarchy(scene, "lamp").matches == Entities{lamp, lampshade});
   CHECK(pk::SearchHierarchy(scene, "t L").matches == Entities{lamp});
   CHECK(pk::SearchHierarchy(scene, "HOUSE").matches == Entities{house});
   CHECK(pk::SearchHierarchy(scene, "houses").matches.empty());
   CHECK(pk::SearchHierarchy(scene, "houses").shown.empty());
   CHECK(pk::SearchHierarchy(scene, "").matches.empty());
}


TEST_CASE("Searching the hierarchy shows the ancestors of what it finds, and nothing else", "[Editor][Search]") {
   pk::Scene scene(1);
   const pk::Entity street = scene.CreateEntity("Street");
   const pk::Entity post = scene.CreateEntity("Post", street);
   const pk::Entity lamp = scene.CreateEntity("Lamp", post);
   const pk::Entity second = scene.CreateEntity("Second Lamp", post);
   scene.CreateEntity("Bulb", lamp);
   scene.CreateEntity("Bench", street);
   scene.CreateEntity("House");

   const pk::HierarchySearchResult result = pk::SearchHierarchy(scene, "lamp");
   CHECK(result.matches == Entities{lamp, second});
   CHECK(result.shown == Entities{street, post, lamp, second});

   // An entity that matches may also be the ancestor of one that does.
   const pk::HierarchySearchResult nested = pk::SearchHierarchy(scene, "b");
   CHECK(nested.matches.size() == 2);
   CHECK(nested.shown.size() == 5);
   CHECK(pk::SearchHierarchy(scene, "st").matches == Entities{street, post});
}
