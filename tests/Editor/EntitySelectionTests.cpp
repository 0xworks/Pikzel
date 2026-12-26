#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EntitySelection.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <vector>

namespace pk = Pikzel;

namespace {

std::vector<pk::Entity>
GetEntities(const pk::EntitySelection& selection) {
   return {selection.GetEntities().begin(), selection.GetEntities().end()};
}

}


TEST_CASE("The last entity selected is the active one", "[Editor][Selection]") {
   pk::Scene scene(1);
   const pk::Entity a = scene.CreateEntity("A");
   const pk::Entity b = scene.CreateEntity("B");
   const pk::Entity c = scene.CreateEntity("C");
   pk::EntitySelection selection;
   CHECK(selection.IsEmpty());
   CHECK(selection.GetActive().IsNull());

   selection.Set(a);
   selection.Toggle(b);
   selection.Toggle(c);
   CHECK(GetEntities(selection) == std::vector{a, b, c});
   CHECK(selection.GetActive() == c);

   // Taking the active one out makes the one before it active; taking another out changes nothing.
   selection.Toggle(c);
   CHECK(selection.GetActive() == b);
   selection.Toggle(a);
   CHECK(GetEntities(selection) == std::vector{b});

   selection.Set({a, b, c});
   selection.SetActive(a);
   CHECK(selection.GetActive() == a);
   CHECK(selection.GetEntities().size() == 3);

   selection.Set(b);
   CHECK(GetEntities(selection) == std::vector{b});
   selection.Set(pk::Entity());
   CHECK(selection.IsEmpty());
}


TEST_CASE("Adding entities keeps those selected, and makes the last new one active", "[Editor][Selection]") {
   pk::Scene scene(1);
   const pk::Entity a = scene.CreateEntity("A");
   const pk::Entity b = scene.CreateEntity("B");
   const pk::Entity c = scene.CreateEntity("C");
   pk::EntitySelection selection;
   selection.Set(b);

   selection.Add(std::vector{a, c, b});
   CHECK(GetEntities(selection) == std::vector{b, a, c});
   CHECK(selection.GetActive() == c);

   // Nothing, or nothing new, leaves the active one as it was.
   selection.SetActive(a);
   selection.Add({});
   selection.Add(std::vector{b, c});
   CHECK(GetEntities(selection) == std::vector{b, c, a});
}


TEST_CASE("A range of rows can be selected in either direction", "[Editor][Selection]") {
   pk::Scene scene(1);
   std::vector<pk::Entity> rows;
   for (int i = 0; i < 5; ++i) {
      rows.push_back(scene.CreateEntity());
   }
   pk::EntitySelection selection;
   const auto isSelected = [&](const std::vector<int>& expected) {
      for (int i = 0; i < 5; ++i) {
         if (selection.Contains(rows[static_cast<std::size_t>(i)]) != std::ranges::contains(expected, i)) {
            return false;
         }
      }
      return true;
   };

   selection.SetRange(rows, rows[1], rows[3]);
   CHECK(isSelected({1, 2, 3}));
   CHECK(selection.GetActive() == rows[3]);
   selection.SetRange(rows, rows[1], rows[0]);
   CHECK(isSelected({0, 1}));
   CHECK(selection.GetActive() == rows[0]);
   selection.SetRange(rows, rows[2], rows[2]);
   CHECK(isSelected({2}));

   // An anchor that is not among the rows, such as one in a branch since closed.
   selection.SetRange(std::span(rows).first(3), rows[4], rows[1]);
   CHECK(isSelected({1}));
}


TEST_CASE("Entities that are destroyed are deselected", "[Editor][Selection]") {
   pk::Scene scene(1);
   const pk::Entity a = scene.CreateEntity("A");
   const pk::Entity b = scene.CreateEntity("B");
   const pk::Entity child = scene.CreateEntity("Child", b);
   pk::EntitySelection selection;
   selection.Set({a, b, child});
   scene.DestroyEntity(b);
   // Takes the slot of one of those destroyed.
   scene.CreateEntity("Newcomer");
   selection.RemoveInvalid(scene);
   CHECK(GetEntities(selection) == std::vector{a});
}


TEST_CASE("The topmost of a set of entities come in hierarchy order", "[Editor][Selection]") {
   pk::Scene scene(1);
   const pk::Entity root = scene.CreateEntity("Root");
   const pk::Entity a = scene.CreateEntity("A", root);
   const pk::Entity underA = scene.CreateEntity("Under A", a);
   const pk::Entity deepUnderA = scene.CreateEntity("Deep under A", underA);
   const pk::Entity b = scene.CreateEntity("B", root);
   const pk::Entity c = scene.CreateEntity("C", root);

   CHECK(pk::GetTopmostEntities(scene, {}).empty());
   CHECK(pk::GetTopmostEntities(scene, std::array{underA}) == std::vector{underA});
   CHECK(pk::GetTopmostEntities(scene, std::array{c, b, underA}) == std::vector{underA, b, c});
   // The entity between them need not be selected.
   CHECK(pk::GetTopmostEntities(scene, std::array{deepUnderA, c, a}) == std::vector{a, c});
   CHECK(pk::GetTopmostEntities(scene, std::array{deepUnderA, c, a, root}) == std::vector{root});

   scene.DestroyEntity(b);
   CHECK(pk::GetTopmostEntities(scene, std::array{b}).empty());
   CHECK(pk::GetTopmostEntities(scene, std::array{b, c}) == std::vector{c});
}
