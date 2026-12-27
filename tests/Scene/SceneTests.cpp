#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/ModelSplitter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cstdint>
#include <format>
#include <numbers>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;

// A component used only by these tests.
struct Health {
   int Value = 100;
};

// A tag component: no data, used only to select entities.
struct Selected {};

std::vector<pk::Entity>
GetRoots(const pk::Scene& scene) {
   std::vector<pk::Entity> roots;
   scene.ForEachRoot([&](const pk::Entity root) {
      roots.push_back(root);
   });
   return roots;
}


std::vector<pk::Entity>
GetChildren(const pk::Scene& scene, const pk::Entity parent) {
   std::vector<pk::Entity> children;
   scene.ForEachChild(parent, [&children](const pk::Entity child) {
      children.push_back(child);
   });
   return children;
}

void
CheckTranslation(const rtm::matrix3x4f& matrix, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(matrix.w_axis), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(matrix.w_axis), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(matrix.w_axis), WithinAbs(z, s_Tolerance));
}

void
CheckMatricesEqual(const rtm::matrix3x4f& a, const rtm::matrix3x4f& b) {
   const rtm::vector4f aAxes[] = {a.x_axis, a.y_axis, a.z_axis, a.w_axis};
   const rtm::vector4f bAxes[] = {b.x_axis, b.y_axis, b.z_axis, b.w_axis};
   for (int axis = 0; axis < 4; ++axis) {
      CHECK_THAT(rtm::vector_get_x(aAxes[axis]), WithinAbs(rtm::vector_get_x(bAxes[axis]), s_Tolerance));
      CHECK_THAT(rtm::vector_get_y(aAxes[axis]), WithinAbs(rtm::vector_get_y(bAxes[axis]), s_Tolerance));
      CHECK_THAT(rtm::vector_get_z(aAxes[axis]), WithinAbs(rtm::vector_get_z(bAxes[axis]), s_Tolerance));
   }
}

}


TEST_CASE("Entity handles", "[Scene]") {
   pk::Scene scene;

   SECTION("a default handle is null and never valid") {
      const pk::Entity entity;
      CHECK(entity.IsNull());
      CHECK_FALSE(scene.IsValid(entity));
      CHECK(std::format("{}", entity) == "Entity(null)");
   }

   SECTION("created entities have the core components") {
      const pk::Entity entity = scene.CreateEntity();
      REQUIRE(scene.IsValid(entity));
      CHECK_FALSE(entity.IsNull());
      CHECK(scene.GetEntityCount() == 1);
      CHECK(scene.Get<const pk::Id>(entity).Value != 0);
      CHECK(scene.Has<pk::Transform>(entity));
      CHECK(scene.Has<pk::WorldTransform>(entity));
      CHECK(scene.Get<const pk::Hierarchy>(entity).Parent.IsNull());
      CHECK_FALSE(scene.Has<pk::Name>(entity));
   }

   SECTION("names are optional") {
      const pk::Entity named = scene.CreateEntity("Crate");
      CHECK(scene.Get<pk::Name>(named).Value == "Crate");
      scene.Remove<pk::Name>(named);
      CHECK_FALSE(scene.Has<pk::Name>(named));

      const pk::Entity unnamed = scene.CreateEntity();
      scene.Add<pk::Name>(unnamed, "Later");
      CHECK(scene.Get<pk::Name>(unnamed).Value == "Later");
   }

   SECTION("a destroyed entity's handle stays invalid when its slot is reused") {
      const pk::Entity first = scene.CreateEntity();
      scene.DestroyEntity(first);
      CHECK_FALSE(scene.IsValid(first));
      CHECK(scene.GetEntityCount() == 0);

      const pk::Entity second = scene.CreateEntity();
      CHECK(scene.IsValid(second));
      CHECK_FALSE(scene.IsValid(first));
      CHECK(second != first);
      CHECK(second.GetIndex() == first.GetIndex());
      CHECK(second.GetVersion() != first.GetVersion());
   }

   SECTION("raw handles find their entity while it lives") {
      const pk::Entity first = scene.CreateEntity();
      const uint32_t handle = first.GetHandle();
      CHECK(scene.FindEntityByHandle(handle) == first);
      CHECK(scene.FindEntityByHandle(pk::Entity{}.GetHandle()).IsNull());

      // The slot is reused, but the old handle's version no longer matches.
      scene.DestroyEntity(first);
      const pk::Entity second = scene.CreateEntity();
      CHECK(scene.FindEntityByHandle(handle).IsNull());
      CHECK(scene.FindEntityByHandle(second.GetHandle()) == second);
   }

   SECTION("handles hash by identity") {
      std::unordered_set<pk::Entity> set;
      const pk::Entity a = scene.CreateEntity();
      const pk::Entity b = scene.CreateEntity();
      set.insert(a);
      set.insert(b);
      set.insert(a);
      CHECK(set.size() == 2);
   }
}


TEST_CASE("Entity Ids", "[Scene]") {
   pk::Scene scene;

   SECTION("every entity gets a distinct Id that finds it") {
      std::unordered_set<pk::Id> ids;
      std::vector<pk::Entity> entities;
      for (int i = 0; i < 100; ++i) {
         entities.push_back(scene.CreateEntity());
         ids.insert(scene.Get<const pk::Id>(entities.back()));
      }
      CHECK(ids.size() == 100);
      CHECK_FALSE(ids.contains(pk::Id{}));
      for (const pk::Entity entity : entities) {
         CHECK(scene.FindEntity(scene.Get<const pk::Id>(entity)) == entity);
      }
   }

   SECTION("a destroyed entity's Id no longer finds anything") {
      const pk::Entity parent = scene.CreateEntity();
      const pk::Entity child = scene.CreateEntity(parent);
      const pk::Id parentId = scene.Get<const pk::Id>(parent);
      const pk::Id childId = scene.Get<const pk::Id>(child);
      scene.DestroyEntity(parent);
      CHECK(scene.FindEntity(parentId).IsNull());
      CHECK(scene.FindEntity(childId).IsNull());
      CHECK(scene.GetEntityCount() == 0);
   }

   SECTION("entities can be recreated with a saved Id") {
      const pk::Id saved = {0x1234'5678'9abc'def0};
      const pk::Entity parent = scene.CreateEntity();
      const pk::Entity entity = scene.CreateEntityWithId(saved, parent);
      CHECK(scene.Get<const pk::Id>(entity) == saved);
      CHECK(scene.FindEntity(saved) == entity);
      CHECK(scene.GetParent(entity) == parent);
      CHECK(std::format("{}", saved) == "123456789abcdef0");
   }

   SECTION("an explicit seed makes Ids reproducible") {
      pk::Scene first(42);
      pk::Scene second(42);
      for (int i = 0; i < 10; ++i) {
         CHECK(first.Get<const pk::Id>(first.CreateEntity()) == second.Get<const pk::Id>(second.CreateEntity()));
      }
   }

   SECTION("unknown Ids find nothing") {
      CHECK(scene.FindEntity(pk::Id{}).IsNull());
      CHECK(scene.FindEntity(pk::Id{12345}).IsNull());
   }
}


TEST_CASE("Components", "[Scene]") {
   pk::Scene scene;
   const pk::Entity entity = scene.CreateEntity();

   SECTION("add, get, try-get and remove") {
      CHECK_FALSE(scene.Has<Health>(entity));
      CHECK(scene.TryGet<Health>(entity) == nullptr);

      scene.Add<Health>(entity, 50).Value += 1;
      REQUIRE(scene.Has<Health>(entity));
      CHECK(scene.Get<Health>(entity).Value == 51);
      REQUIRE(scene.TryGet<Health>(entity) != nullptr);

      scene.Remove<Health>(entity);
      CHECK_FALSE(scene.Has<Health>(entity));
   }

   SECTION("tag components") {
      scene.Add<Selected>(entity);
      CHECK(scene.Has<Selected>(entity));
      scene.Remove<Selected>(entity);
      CHECK_FALSE(scene.Has<Selected>(entity));
   }

   SECTION("Each visits exactly the entities with every listed component") {
      const pk::Entity other = scene.CreateEntity();
      const pk::Entity selected = scene.CreateEntity();
      scene.Add<Health>(entity);
      scene.Add<Health>(selected, 10);
      scene.Add<Selected>(selected);

      int healthCount = 0;
      scene.Each<Health>([&](pk::Entity, Health& health) {
         health.Value -= 5;
         ++healthCount;
      });
      CHECK(healthCount == 2);
      CHECK(scene.Get<Health>(entity).Value == 95);

      std::vector<pk::Entity> visited;
      const pk::Scene& constScene = scene;
      constScene.Each<const Health, const Selected>([&](const pk::Entity e, const Health& health) {
         CHECK(health.Value == 5);
         visited.push_back(e);
      });
      CHECK(visited == std::vector{selected});

      int idCount = 0;
      constScene.Each<const pk::Id>([&](pk::Entity, const pk::Id&) {
         ++idCount;
      });
      CHECK(idCount == 3);
      CHECK(scene.IsValid(other));
   }

   SECTION("destroying an entity removes its components") {
      scene.Add<Health>(entity);
      scene.DestroyEntity(entity);
      int count = 0;
      scene.Each<Health>([&](pk::Entity, Health&) {
         ++count;
      });
      CHECK(count == 0);
   }
}


TEST_CASE("Hierarchy", "[Scene]") {
   pk::Scene scene;
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity a = scene.CreateEntity("A", parent);
   const pk::Entity b = scene.CreateEntity("B", parent);
   const pk::Entity c = scene.CreateEntity("C", parent);

   SECTION("children keep the order they were added in") {
      CHECK(GetChildren(scene, parent) == std::vector{a, b, c});
      CHECK(scene.GetParent(b) == parent);
      CHECK(scene.Get<const pk::Hierarchy>(b).PrevSibling == a);
      CHECK(scene.Get<const pk::Hierarchy>(b).NextSibling == c);
   }

   SECTION("re-parenting a middle child relinks its siblings") {
      const pk::Entity other = scene.CreateEntity("Other");
      scene.SetParent(b, other);
      CHECK(GetChildren(scene, parent) == std::vector{a, c});
      CHECK(scene.Get<const pk::Hierarchy>(a).NextSibling == c);
      CHECK(scene.Get<const pk::Hierarchy>(c).PrevSibling == a);
      CHECK(GetChildren(scene, other) == std::vector{b});
      CHECK(scene.Get<const pk::Hierarchy>(b).PrevSibling.IsNull());
      CHECK(scene.Get<const pk::Hierarchy>(b).NextSibling.IsNull());
   }

   SECTION("re-parenting the first child, then making it a root") {
      scene.SetParent(a, c);
      CHECK(GetChildren(scene, parent) == std::vector{b, c});
      CHECK(scene.Get<const pk::Hierarchy>(parent).FirstChild == b);
      CHECK(scene.Get<const pk::Hierarchy>(b).PrevSibling.IsNull());
      CHECK(scene.IsAncestorOf(parent, a));

      scene.SetParent(a, {});
      CHECK(scene.GetParent(a).IsNull());
      CHECK(GetChildren(scene, c).empty());
      CHECK_FALSE(scene.IsAncestorOf(parent, a));
   }

   SECTION("setting the same parent again keeps the order") {
      scene.SetParent(a, parent);
      CHECK(GetChildren(scene, parent) == std::vector{a, b, c});
   }

   SECTION("placing a child among its siblings, and among another parent's children") {
      scene.PlaceChild(c, parent, {});
      CHECK(GetChildren(scene, parent) == std::vector{c, a, b});
      scene.PlaceChild(c, parent, a);
      CHECK(GetChildren(scene, parent) == std::vector{a, c, b});
      scene.PlaceChild(a, parent, b);
      CHECK(GetChildren(scene, parent) == std::vector{c, b, a});
      // Where it is already.
      scene.PlaceChild(b, parent, c);
      CHECK(GetChildren(scene, parent) == std::vector{c, b, a});

      const pk::Entity other = scene.CreateEntity("Other");
      const pk::Entity d = scene.CreateEntity("D", other);
      scene.PlaceChild(d, parent, c);
      CHECK(GetChildren(scene, parent) == std::vector{c, d, b, a});
      CHECK(GetChildren(scene, other).empty());
   }

   SECTION("ancestry") {
      const pk::Entity grandchild = scene.CreateEntity("Grandchild", b);
      CHECK(scene.IsAncestorOf(parent, grandchild));
      CHECK(scene.IsAncestorOf(b, grandchild));
      CHECK_FALSE(scene.IsAncestorOf(a, grandchild));
      CHECK_FALSE(scene.IsAncestorOf(grandchild, grandchild));
      CHECK_FALSE(scene.IsAncestorOf(grandchild, parent));
   }

   SECTION("destroying an entity destroys its subtree and relinks its siblings") {
      const pk::Entity grandchild = scene.CreateEntity("Grandchild", b);
      scene.DestroyEntity(b);
      CHECK_FALSE(scene.IsValid(b));
      CHECK_FALSE(scene.IsValid(grandchild));
      CHECK(scene.GetEntityCount() == 3);
      CHECK(GetChildren(scene, parent) == std::vector{a, c});

      scene.DestroyEntity(parent);
      CHECK(scene.GetEntityCount() == 0);
   }
}


TEST_CASE("Roots have an order, as siblings do", "[Scene][Order]") {
   pk::Scene scene;
   CHECK(GetRoots(scene).empty());
   const pk::Entity a = scene.CreateEntity("A");
   const pk::Entity b = scene.CreateEntity("B");
   const pk::Entity c = scene.CreateEntity("C");
   const pk::Entity child = scene.CreateEntity("Child", b);
   CHECK(GetRoots(scene) == std::vector{a, b, c});

   SECTION("entities become roots, and stop being them") {
      scene.SetParent(child, {});
      CHECK(GetRoots(scene) == std::vector{a, b, c, child});
      scene.SetParent(b, a);
      CHECK(GetRoots(scene) == std::vector{a, c, child});
      scene.PlaceChild(b, {}, a);
      CHECK(GetRoots(scene) == std::vector{a, b, c, child});
   }

   SECTION("reordering") {
      scene.PlaceChild(c, {}, {});
      CHECK(GetRoots(scene) == std::vector{c, a, b});
      scene.PlaceChild(c, {}, b);
      CHECK(GetRoots(scene) == std::vector{a, b, c});
      // The last root is still known, so a new one goes after it.
      const pk::Entity d = scene.CreateEntity("D");
      CHECK(GetRoots(scene) == std::vector{a, b, c, d});
   }

   SECTION("destroying the first, the last and the only one") {
      scene.DestroyEntity(c);
      CHECK(GetRoots(scene) == std::vector{a, b});
      scene.DestroyEntity(a);
      CHECK(GetRoots(scene) == std::vector{b});
      scene.DestroyEntity(b);
      CHECK(GetRoots(scene).empty());
      const pk::Entity d = scene.CreateEntity("D");
      CHECK(GetRoots(scene) == std::vector{d});
   }

   SECTION("moving the scene keeps it") {
      pk::Scene moved = std::move(scene);
      CHECK(GetRoots(moved) == std::vector{a, b, c});
      const pk::Entity d = moved.CreateEntity("D");
      CHECK(GetRoots(moved) == std::vector{a, b, c, d});
   }
}


TEST_CASE("World transforms", "[Scene]") {
   pk::Scene scene;
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity child = scene.CreateEntity("Child", parent);

   pk::Transform& parentTransform = scene.Get<pk::Transform>(parent);
   parentTransform.Translation = rtm::vector_set(1.0f, 2.0f, 3.0f);
   parentTransform.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), std::numbers::pi_v<float> / 2.0f);
   parentTransform.Scale = rtm::vector_set(2.0f);

   scene.Get<pk::Transform>(child).Translation = rtm::vector_set(10.0f, 0.0f, 0.0f);

   scene.UpdateWorldTransforms();

   CheckTranslation(scene.Get<pk::WorldTransform>(parent).Matrix, 1.0f, 2.0f, 3.0f);

   // The child's offset of 10 along X is scaled by 2, then turned 90 degrees about +Y,
   // which takes +X to -Z, then moved by the parent's translation.
   CheckTranslation(scene.Get<pk::WorldTransform>(child).Matrix, 1.0f, 2.0f, 3.0f - 20.0f);

   SECTION("re-parenting takes effect at the next update") {
      scene.SetParent(child, {});
      CheckTranslation(scene.Get<pk::WorldTransform>(child).Matrix, 1.0f, 2.0f, -17.0f);
      scene.UpdateWorldTransforms();
      CheckTranslation(scene.Get<pk::WorldTransform>(child).Matrix, 10.0f, 0.0f, 0.0f);
   }
}


TEST_CASE("Computing a world matrix without an update", "[Scene]") {
   pk::Scene scene;
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity child = scene.CreateEntity("Child", parent);
   const pk::Entity grandchild = scene.CreateEntity("Grandchild", child);

   scene.Get<pk::Transform>(parent).Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.7f);
   scene.Get<pk::Transform>(parent).Scale = rtm::vector_set(2.0f, 1.0f, 3.0f);
   scene.Get<pk::Transform>(child).Translation = rtm::vector_set(1.0f, 2.0f, 3.0f);
   scene.Get<pk::Transform>(child).Rotation = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -0.4f);
   scene.Get<pk::Transform>(grandchild).Translation = rtm::vector_set(0.0f, 0.0f, -5.0f);

   // Computed straight from the Transforms, before any update, it agrees with the update.
   const rtm::matrix3x4f computed = scene.ComputeWorldMatrix(grandchild);
   scene.UpdateWorldTransforms();
   CheckMatricesEqual(computed, scene.Get<pk::WorldTransform>(grandchild).Matrix);
}


TEST_CASE("An entity attached to a joint is placed through the joint", "[Scene]") {
   pk::Scene scene;
   const pk::Entity character = scene.CreateEntity("Character");
   const pk::Entity sword = scene.CreateEntity("Sword", character);
   const pk::Entity gem = scene.CreateEntity("Gem", sword);
   scene.Get<pk::Transform>(character).Translation = rtm::vector_set(10.0f, 0.0f, 0.0f);
   scene.Get<pk::Transform>(sword).Translation = rtm::vector_set(1.0f, 0.0f, 0.0f);
   scene.Get<pk::Transform>(gem).Translation = rtm::vector_set(0.0f, 0.0f, 1.0f);

   // The joint, in the character's space, as the animation system would set it: 2 up, turned 90
   // degrees about +Z (taking +X to +Y) and scaled by 2.
   pk::Socket& socket = scene.Add<pk::Socket>(sword, pk::Socket{.Joint = "Hand"});
   socket.JointTransform = {.Translation = rtm::vector_set(0.0f, 2.0f, 0.0f), .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), std::numbers::pi_v<float> / 2.0f), .Scale = rtm::vector_set(2.0f)};

   // The sword's offset of 1 along X is scaled by the joint, turned onto +Y, moved up to the joint
   // and over with the character. Its child comes along.
   const rtm::matrix3x4f computedSword = scene.ComputeWorldMatrix(sword);
   const rtm::matrix3x4f computedGem = scene.ComputeWorldMatrix(gem);
   scene.UpdateWorldTransforms();
   CheckTranslation(scene.Get<pk::WorldTransform>(sword).Matrix, 10.0f, 4.0f, 0.0f);
   CheckTranslation(scene.Get<pk::WorldTransform>(gem).Matrix, 10.0f, 4.0f, 2.0f);
   CheckMatricesEqual(computedSword, scene.Get<pk::WorldTransform>(sword).Matrix);
   CheckMatricesEqual(computedGem, scene.Get<pk::WorldTransform>(gem).Matrix);

   // What the sword's Transform is relative to is the joint, and turning a world transform back
   // through it gives the Transform again.
   const pk::Transform parentWorld = scene.ComputeParentWorldTransform(sword);
   CHECK_THAT(rtm::vector_get_y(parentWorld.Translation), WithinAbs(2.0f, s_Tolerance));
   const pk::Transform local = pk::RelativeTransform(scene.ComputeWorldTransform(sword), parentWorld, pk::Transform{});
   CHECK_THAT(rtm::vector_get_x(local.Translation), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(local.Translation), WithinAbs(0.0f, s_Tolerance));

   // An unattached entity's parent world transform is its parent's, and a root's the identity.
   CHECK_THAT(rtm::vector_get_x(scene.ComputeParentWorldTransform(gem).Translation), WithinAbs(10.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(scene.ComputeParentWorldTransform(character).Translation), WithinAbs(0.0f, s_Tolerance));

   // Without the Socket, it is an ordinary child again.
   scene.Remove<pk::Socket>(sword);
   scene.UpdateWorldTransforms();
   CheckTranslation(scene.Get<pk::WorldTransform>(sword).Matrix, 11.0f, 0.0f, 0.0f);
}


TEST_CASE("The hierarchy never shears", "[Scene]") {
   // A parent stretched along X, with a child turned 45 degrees about Z. Multiplying their
   // matrices would stretch the child along the parent's X, which is diagonal to the child's
   // own axes, and skew it.
   pk::Scene scene;
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity child = scene.CreateEntity("Child", parent);
   scene.Get<pk::Transform>(parent).Scale = rtm::vector_set(3.0f, 1.0f, 1.0f);
   pk::Transform& childTransform = scene.Get<pk::Transform>(child);
   childTransform.Translation = rtm::vector_set(1.0f, 1.0f, 0.0f);
   childTransform.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), std::numbers::pi_v<float> / 4.0f);
   scene.UpdateWorldTransforms();

   const rtm::matrix3x4f world = scene.Get<pk::WorldTransform>(child).Matrix;
   CHECK_THAT(rtm::vector_dot3(world.x_axis, world.y_axis), WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_dot3(world.x_axis, world.z_axis), WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_dot3(world.y_axis, world.z_axis), WithinAbs(0.0f, s_Tolerance));

   // The parent's scale still sizes the child, along the child's own axes, and still spreads
   // out its position, along the parent's.
   CHECK_THAT(static_cast<float>(rtm::vector_length3(world.x_axis)), WithinAbs(3.0f, s_Tolerance));
   CHECK_THAT(static_cast<float>(rtm::vector_length3(world.y_axis)), WithinAbs(1.0f, s_Tolerance));
   CheckTranslation(world, 3.0f, 1.0f, 0.0f);
}


TEST_CASE("Relative transforms undo combining", "[Scene]") {
   const auto checkTransformsEqual = [](const pk::Transform& a, const pk::Transform& b) {
      CheckMatricesEqual(pk::MatrixFromTransform(a), pk::MatrixFromTransform(b));
   };

   const pk::Transform local{
      .Translation = rtm::vector_set(1.0f, -2.0f, 3.0f),
      .Rotation = rtm::quat_normalize(rtm::quat_set(0.2f, -0.5f, 0.3f, 0.8f)),
      .Scale = rtm::vector_set(0.5f, 2.0f, 1.5f),
   };

   SECTION("under a rotated parent with non-uniform scale") {
      const pk::Transform parent{
         .Translation = rtm::vector_set(4.0f, 0.0f, -1.0f),
         .Rotation = rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_set(1.0f, 1.0f, 0.0f)), 0.9f),
         .Scale = rtm::vector_set(2.0f, 1.0f, 3.0f),
      };
      const pk::Transform world = pk::CombineTransforms(local, parent);
      checkTransformsEqual(pk::RelativeTransform(world, parent, {}), local);
   }

   SECTION("under a mirrored parent") {
      // Mirrors combine through matrices, so with a parent scale of the same size on every
      // axis the result is exactly the matrix product, and undoing it gets the local back.
      const pk::Transform parent{
         .Translation = rtm::vector_set(0.0f, 1.0f, 0.0f),
         .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.6f),
         .Scale = rtm::vector_set(-2.0f, 2.0f, 2.0f),
      };
      const pk::Transform world = pk::CombineTransforms(local, parent);
      CheckMatricesEqual(pk::MatrixFromTransform(world), rtm::matrix_mul(pk::MatrixFromTransform(local), pk::MatrixFromTransform(parent)));
      checkTransformsEqual(pk::RelativeTransform(world, parent, {}), local);
   }

   SECTION("a collapsed parent axis keeps the fallback's translation and scale on it") {
      const pk::Transform parent{.Scale = rtm::vector_set(1.0f, 0.0f, 1.0f)};
      const pk::Transform world = pk::CombineTransforms(local, parent);
      const pk::Transform result = pk::RelativeTransform(world, parent, local);
      checkTransformsEqual(result, local);
   }
}


TEST_CASE("Transforms from matrices", "[Scene]") {
   const auto roundTrip = [](const pk::Transform& transform) {
      const rtm::matrix3x4f matrix = rtm::matrix_from_vqv(transform.Rotation, transform.Translation, transform.Scale);
      const pk::Transform result = pk::TransformFromMatrix(matrix);
      CheckMatricesEqual(rtm::matrix_from_vqv(result.Rotation, result.Translation, result.Scale), matrix);
      return result;
   };

   SECTION("a transform's matrix gives back the same transform") {
      const pk::Transform transform{
         .Translation = rtm::vector_set(1.0f, -2.0f, 3.0f),
         .Rotation = rtm::quat_normalize(rtm::quat_set(0.2f, -0.5f, 0.3f, 0.8f)),
         .Scale = rtm::vector_set(0.5f, 2.0f, 4.0f),
      };
      const pk::Transform result = roundTrip(transform);
      CHECK_THAT(rtm::vector_get_x(result.Scale), WithinAbs(0.5f, s_Tolerance));
      CHECK_THAT(rtm::vector_get_y(result.Scale), WithinAbs(2.0f, s_Tolerance));
      CHECK_THAT(rtm::vector_get_z(result.Scale), WithinAbs(4.0f, s_Tolerance));
      CHECK_THAT(rtm::vector_get_z(result.Translation), WithinAbs(3.0f, s_Tolerance));
      // q and -q are the same rotation, so compare up to sign.
      CHECK_THAT(rtm::scalar_abs(rtm::quat_dot(result.Rotation, transform.Rotation)), WithinAbs(1.0f, s_Tolerance));
   }

   SECTION("a mirror goes into the X scale") {
      const pk::Transform result = roundTrip({.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), 1.0f), .Scale = rtm::vector_set(1.0f, -2.0f, 1.0f)});
      CHECK(rtm::vector_get_x(result.Scale) < 0.0f);
      CHECK(rtm::vector_get_y(result.Scale) > 0.0f);
   }

   SECTION("a collapsed axis gets zero scale") {
      const pk::Transform result = roundTrip({.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.5f), .Scale = rtm::vector_set(1.0f, 0.0f, 2.0f)});
      CHECK_THAT(rtm::vector_get_y(result.Scale), WithinAbs(0.0f, s_Tolerance));
   }

   SECTION("a sheared matrix keeps its X axis and axis lengths") {
      // X along +X, Y leaning towards X: a parallelogram, which no Transform makes.
      const rtm::matrix3x4f sheared = rtm::matrix_set(rtm::vector_set(2.0f, 0.0f, 0.0f), rtm::vector_set(1.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 0.0f, 1.0f), rtm::vector_set(0.0f, 0.0f, 0.0f, 1.0f));
      const pk::Transform result = pk::TransformFromMatrix(sheared);
      const rtm::matrix3x4f rebuilt = rtm::matrix_from_vqv(result.Rotation, result.Translation, result.Scale);
      CHECK_THAT(rtm::vector_get_x(rebuilt.x_axis), WithinAbs(2.0f, s_Tolerance));
      CHECK_THAT(rtm::vector_get_y(rebuilt.x_axis), WithinAbs(0.0f, s_Tolerance));
      CHECK_THAT(static_cast<float>(rtm::vector_length3(rebuilt.y_axis)), WithinAbs(std::numbers::sqrt2_v<float>, s_Tolerance));
      CHECK_THAT(rtm::vector_get_x(rebuilt.y_axis), WithinAbs(0.0f, s_Tolerance));
   }
}


TEST_CASE("Instantiating a model", "[Scene]") {
   // Node 0 (a root) has children 1 and 2, in that order; node 1 has a mesh and node 2 a
   // light. Node 3 is a second root. Node 4 is unreachable and must be skipped.
   pk::ModelData model;
   model.lights.push_back({.name = "Lamp", .type = pk::LightType::Spot, .intensity = 500.0f, .range = 25.0f});
   model.nodes.resize(5);
   for (pk::NodeData& node : model.nodes) {
      node.localTransform = {rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)};
   }
   model.nodes[0].name = "Root";
   model.nodes[0].localTransform.translation = rtm::vector_set(0.0f, 5.0f, 0.0f);
   model.nodes[0].children = {1, 2};
   model.nodes[1].name = "Body";
   model.nodes[1].mesh = 7;
   model.nodes[1].parent = 0;
   model.nodes[1].localTransform.translation = rtm::vector_set(1.0f, 0.0f, 0.0f);
   model.nodes[2].light = 0;
   model.nodes[2].parent = 0;
   model.nodes[3].name = "Second";
   model.rootNodes = {0, 3};
   model.meshes.resize(8);
   const pk::ModelAsset asset = pk::SplitModel(model, {.High = 1, .Low = 1}, "Robot", {}).model.asset;

   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, asset);
   scene.UpdateWorldTransforms();

   CHECK(scene.GetEntityCount() == 5); // the model root plus nodes 0 to 3
   CHECK(scene.Get<pk::Name>(modelRoot).Value == "Robot");

   const std::vector<pk::Entity> roots = GetChildren(scene, modelRoot);
   REQUIRE(roots.size() == 2);
   CHECK(scene.Get<pk::Name>(roots[0]).Value == "Root");
   CHECK(scene.Get<pk::Name>(roots[1]).Value == "Second");

   const std::vector<pk::Entity> children = GetChildren(scene, roots[0]);
   REQUIRE(children.size() == 2);
   const pk::Entity body = children[0];
   const pk::Entity lamp = children[1];
   CHECK(scene.Get<pk::Name>(body).Value == "Body");
   CHECK(scene.Get<pk::Name>(lamp).Value == "Node 2");

   REQUIRE(scene.Has<pk::MeshInstance>(body));
   REQUIRE(asset.nodes[1].mesh);
   CHECK(scene.Get<pk::MeshInstance>(body).Mesh == *asset.nodes[1].mesh);
   CHECK_FALSE(scene.Has<pk::Light>(body));

   REQUIRE(scene.Has<pk::Light>(lamp));
   const pk::Light& light = scene.Get<pk::Light>(lamp);
   CHECK(light.Type == pk::LightType::Spot);
   CHECK(light.Intensity == 500.0f);
   CHECK(light.Range == 25.0f);

   // World transforms agree with the model's own computation.
   const std::vector<rtm::matrix3x4f> expected = pk::ComputeWorldTransforms(model);
   CheckMatricesEqual(scene.Get<pk::WorldTransform>(roots[0]).Matrix, expected[0]);
   CheckMatricesEqual(scene.Get<pk::WorldTransform>(body).Matrix, expected[1]);
   CheckMatricesEqual(scene.Get<pk::WorldTransform>(lamp).Matrix, expected[2]);
   CheckTranslation(scene.Get<pk::WorldTransform>(body).Matrix, 1.0f, 5.0f, 0.0f);
}


namespace {

// Node 0 (a root) holds the leg's joints, hip (1) and knee (2), and a prop (3) hangs from
// the knee, which may also carry a light. Node 4, a second root, places the skinned body beside the skeleton, as glTF files
// often do. Its one animation, "Lift", raises the hip from y = 1 to y = 3 over 2 seconds.
pk::ImportedModel
ImportSkinnedLeg(const pk::ModelImportSettings& settings = {}, const bool hasLampOnKnee = false) {
   pk::ModelData model;
   for (int i = 0; i < 6; ++i) {
      model.vertices.push_back({.position = {float(i), 0.0f, 0.0f}});
      model.skinVertices.push_back({.joints = {0, 0, 0, 0}, .weights = {i < 3 ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f}});
   }
   model.indices = {0, 1, 2, 0, 1, 2};
   model.meshes.push_back({.name = "Body", .submeshes = {{.firstIndex = 0, .indexCount = 3, .baseVertex = 0, .vertexCount = 3}}, .isSkinned = true});
   model.meshes.push_back({.name = "Prop", .submeshes = {{.firstIndex = 3, .indexCount = 3, .baseVertex = 3, .vertexCount = 3}}});
   model.skins.push_back({.name = "Skin", .joints = {1, 2}, .inverseBindMatrices = {rtm::matrix_identity(), rtm::matrix_identity()}});
   model.nodes.resize(5);
   for (pk::NodeData& node : model.nodes) {
      node.localTransform = {rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)};
   }
   model.nodes[0].name = "Root";
   model.nodes[0].children = {1};
   model.nodes[1].name = "Hip";
   model.nodes[1].localTransform.translation = rtm::vector_set(0.0f, 1.0f, 0.0f);
   model.nodes[1].parent = 0;
   model.nodes[1].children = {2};
   model.nodes[2].name = "Knee";
   model.nodes[2].localTransform.translation = rtm::vector_set(0.0f, -0.5f, 0.0f);
   model.nodes[2].parent = 1;
   model.nodes[2].children = {3};
   if (hasLampOnKnee) {
      model.lights.push_back({.name = "Lamp", .type = pk::LightType::Point});
      model.nodes[2].light = 0;
   }
   model.nodes[3].name = "Prop";
   model.nodes[3].localTransform.translation = rtm::vector_set(0.1f, 0.0f, 0.0f);
   model.nodes[3].mesh = 1;
   model.nodes[3].parent = 2;
   model.nodes[4].name = "Body";
   model.nodes[4].mesh = 0;
   model.nodes[4].skin = 0;
   model.rootNodes = {0, 4};
   pk::AnimationData lift{.name = "Lift"};
   lift.channels.push_back({.node = 1, .path = pk::AnimationPath::Translation, .times = {0.0f, 2.0f}, .values = {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 3.0f, 0.0f)}});
   model.animations.push_back(std::move(lift));
   return pk::SplitModel(model, {.High = 1, .Low = 1}, "Leg", settings);
}

}


TEST_CASE("Instantiating a skinned model", "[Scene][animation]") {
   const pk::ImportedModel imported = ImportSkinnedLeg();
   REQUIRE(imported.skeletons.size() == 1);
   REQUIRE(imported.clips.size() == 1);

   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, imported.model.asset);
   scene.UpdateWorldTransforms();

   // The joints become no entities.
   CHECK(scene.GetEntityCount() == 4); // the model root, Root, Prop and Body
   const std::vector<pk::Entity> roots = GetChildren(scene, modelRoot);
   REQUIRE(roots.size() == 1);
   const pk::Entity root = roots[0];
   CHECK(scene.Get<pk::Name>(root).Value == "Root");

   // The skeleton hangs from Root, so its pose is there. The model's root entity is the
   // character, so it has the Animator, playing the skeleton's first clip, and finds the
   // skeleton below it.
   REQUIRE(scene.Has<pk::SkeletonPose>(root));
   CHECK(scene.Get<pk::SkeletonPose>(root).Skeleton == imported.skeletons[0].id);
   CHECK_FALSE(scene.Has<pk::SkeletonPose>(modelRoot));
   REQUIRE(scene.Has<pk::Animator>(modelRoot));
   CHECK(scene.Get<pk::Animator>(modelRoot).Clip == imported.clips[0].id);
   CHECK_FALSE(scene.Has<pk::Animator>(root));
   CHECK(pk::FindAnimatedSkeleton(scene, modelRoot) == root);

   // The prop is under the entity the skeleton hangs from, attached to the knee it hangs from in
   // the model, at its own offset from it. The skinned body, beside the skeleton in the model, is
   // moved below it, and is attached to nothing.
   const std::vector<pk::Entity> children = GetChildren(scene, root);
   REQUIRE(children.size() == 2);
   const pk::Entity prop = children[0];
   const pk::Entity body = children[1];
   CHECK(scene.Get<pk::Name>(prop).Value == "Prop");
   CHECK(scene.Get<pk::Name>(body).Value == "Body");
   REQUIRE(scene.Has<pk::Socket>(prop));
   CHECK(scene.Get<pk::Socket>(prop).Joint == "Knee");
   CHECK_THAT(rtm::vector_get_x(scene.Get<pk::Transform>(prop).Translation), WithinAbs(0.1f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(scene.Get<pk::Transform>(prop).Translation), WithinAbs(0.0f, s_Tolerance));
   CHECK(scene.Has<pk::MeshInstance>(prop));
   CHECK(scene.Has<pk::MeshInstance>(body));
   CHECK_FALSE(scene.Has<pk::Socket>(body));

   SECTION("a light on a joint gets an entity attached to the joint") {
      const pk::ImportedModel withLamp = ImportSkinnedLeg({}, true);
      pk::Scene lampScene;
      const pk::Entity lampRoot = pk::InstantiateModel(lampScene, withLamp.model.asset);
      const pk::Entity skeleton = pk::FindAnimatedSkeleton(lampScene, lampRoot);
      REQUIRE_FALSE(skeleton.IsNull());
      const std::vector<pk::Entity> attached = GetChildren(lampScene, skeleton);
      REQUIRE(attached.size() == 3); // the knee's light, the prop and the body
      CHECK(lampScene.Get<pk::Name>(attached[0]).Value == "Knee");
      CHECK(lampScene.Has<pk::Light>(attached[0]));
      REQUIRE(lampScene.Has<pk::Socket>(attached[0]));
      CHECK(lampScene.Get<pk::Socket>(attached[0]).Joint == "Knee");
      CHECK_THAT(rtm::vector_length3(lampScene.Get<pk::Transform>(attached[0]).Translation), WithinAbs(0.0f, s_Tolerance));
   }
}


TEST_CASE("The animation system moves entities attached to joints with the joints", "[Scene][animation]") {
   pk::ImportedModel imported = ImportSkinnedLeg();
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   assets.Add(imported.skeletons[0].id, std::move(imported.skeletons[0].asset));
   assets.Add(imported.clips[0].id, std::move(imported.clips[0].asset));
   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, imported.model.asset);
   const pk::Entity root = pk::FindAnimatedSkeleton(scene, modelRoot);
   REQUIRE_FALSE(root.IsNull());
   const pk::Entity prop = GetChildren(scene, root)[0];
   REQUIRE(scene.Has<pk::Socket>(prop));
   const pk::Entity sticker = scene.CreateEntity("Sticker", prop);
   scene.Get<pk::Transform>(sticker).Translation = rtm::vector_set(0.0f, 0.0f, 0.2f);
   scene.Get<pk::Transform>(modelRoot).Translation = rtm::vector_set(5.0f, 0.0f, 0.0f);

   pk::JobPool jobs;
   pk::AnimationSystem animation(assets, jobs);
   animation.LoadAssets(scene);

   // At rest the knee is at y = 0.5, so the prop, 0.1 along X from it, is at (0.1, 0.5, 0) in the
   // character, which stands at x = 5.
   animation.Update(scene, 0.0f);
   scene.UpdateWorldTransforms();
   CheckTranslation(scene.Get<pk::WorldTransform>(prop).Matrix, 5.1f, 0.5f, 0.0f);

   // A quarter of the way through the clip the hip has risen to 1.5 and the knee to 1, and the
   // prop, with what hangs from it, follows.
   animation.Update(scene, 0.5f);
   scene.UpdateWorldTransforms();
   CheckTranslation(scene.Get<pk::WorldTransform>(prop).Matrix, 5.1f, 1.0f, 0.0f);
   CheckTranslation(scene.Get<pk::WorldTransform>(sticker).Matrix, 5.1f, 1.0f, 0.2f);

   SECTION("a joint the skeleton does not have places the entity as an ordinary child") {
      scene.Get<pk::Socket>(prop).Joint = "Elbow";
      animation.Update(scene, 0.5f);
      scene.UpdateWorldTransforms();
      CheckTranslation(scene.Get<pk::WorldTransform>(prop).Matrix, 5.1f, 0.0f, 0.0f);
   }

   SECTION("so does a parent without a skeleton") {
      const pk::Entity plain = scene.CreateEntity("Plain", modelRoot);
      scene.SetParent(prop, plain);
      animation.Update(scene, 0.5f);
      scene.UpdateWorldTransforms();
      CheckTranslation(scene.Get<pk::WorldTransform>(prop).Matrix, 5.1f, 0.0f, 0.0f);
   }
}


TEST_CASE("The animation system plays each Animator's clip", "[Scene][animation]") {
   pk::ImportedModel imported = ImportSkinnedLeg();
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   assets.Add(imported.skeletons[0].id, std::move(imported.skeletons[0].asset));
   assets.Add(imported.clips[0].id, std::move(imported.clips[0].asset));
   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, imported.model.asset);
   const pk::Entity root = pk::FindAnimatedSkeleton(scene, modelRoot);
   REQUIRE_FALSE(root.IsNull());
   pk::Animator& animator = scene.Get<pk::Animator>(modelRoot);
   const pk::SkeletonPose& pose = scene.Get<pk::SkeletonPose>(root);

   pk::JobPool jobs;
   pk::AnimationSystem animation(assets, jobs);
   animation.LoadAssets(scene);

   // Half a second of a two-second clip is a quarter of the way: the hip is at y = 1.5, and
   // the knee 0.5 below it.
   animation.Update(scene, 0.5f);
   CHECK_THAT(animator.Time, WithinAbs(0.25f, 1e-5f));
   REQUIRE(pose.ModelPose.size() == 2);
   CHECK(pose.PoseSkeleton == pose.Skeleton);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(1.5f, 1e-5f));
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[1].translation), WithinAbs(1.0f, 1e-5f));

   // Paused, time stands still; backwards, it wraps round to the end.
   animator.PlaybackRate = 0.0f;
   animation.Update(scene, 0.5f);
   CHECK_THAT(animator.Time, WithinAbs(0.25f, 1e-5f));
   animator.PlaybackRate = -1.0f;
   animation.Update(scene, 1.0f);
   CHECK_THAT(animator.Time, WithinAbs(0.75f, 1e-5f));
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(2.5f, 1e-5f));

   // Without a clip, the skeleton holds its rest pose.
   const pk::AssetId clip = animator.Clip;
   animator.Clip = {};
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(1.0f, 1e-5f));

   // Without an Animator at all, too: the skeleton is still posed, so its meshes are drawn.
   // (Still playing backwards, from 0.75 to 0.5, and with the clip back, the hip is at 2.)
   animator.Clip = clip;
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(2.0f, 1e-5f));
   scene.Remove<pk::Animator>(modelRoot);
   animation.Update(scene, 0.5f);
   REQUIRE(pose.ModelPose.size() == 2);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(1.0f, 1e-5f));
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[1].translation), WithinAbs(0.5f, 1e-5f));
}


TEST_CASE("The animation system plays an Animator's graph, in place of its clip", "[Scene][animation]") {
   pk::ImportedModel imported = ImportSkinnedLeg();
   const pk::AssetId clipId = imported.clips[0].id;
   const pk::AssetId graphId{.High = 9, .Low = 9};
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   assets.Add(imported.skeletons[0].id, std::move(imported.skeletons[0].asset));
   assets.Add(clipId, std::move(imported.clips[0].asset));
   // A Play Clip of the leg's clip at twice its speed, with the speed as a constant (slot 1,
   // after the one graph input).
   const pk::AnimationGraphNode play{.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 1, .state = 0};
   assets.Add(graphId, pk::AnimationGraphAsset{.name = "Graph", .graph = pk::CompiledAnimationGraph({play}, 0, {clipId}, {{.name = "unused", .defaultValue = 0.0f}}, {2.0f})});

   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, imported.model.asset);
   const pk::Entity root = pk::FindAnimatedSkeleton(scene, modelRoot);
   REQUIRE_FALSE(root.IsNull());
   pk::Animator& animator = scene.Get<pk::Animator>(modelRoot);
   animator.Graph = graphId;
   const pk::SkeletonPose& pose = scene.Get<pk::SkeletonPose>(root);

   pk::JobPool jobs;
   pk::AnimationSystem animation(assets, jobs);
   animation.LoadAssets(scene);

   // Half a second of a two-second clip at double speed is halfway: the hip is at y = 2. The
   // Animator's own time is not used.
   animation.Update(scene, 0.5f);
   REQUIRE(pose.ModelPose.size() == 2);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(2.0f, 1e-5f));
   CHECK(animator.Time == 0.0f);
   // The graph's input takes the Animator's value for it, or the graph's default without one.
   // A value for an input the graph does not have is kept, and ignored.
   const auto inputValue = [&] {
      const pk::AnimationGraphInstance* instance = animation.FindGraphInstance(scene, modelRoot);
      REQUIRE(instance != nullptr);
      return instance->GetInputValues()[0];
   };
   CHECK(inputValue() == 0.0f);
   animator.Inputs = {{"unused", 3.0f}, {"gone", 7.0f}};
   animation.Update(scene, 0.0f);
   CHECK(inputValue() == 3.0f);
   animator.Inputs.erase("unused");
   animation.Update(scene, 0.0f);
   CHECK(inputValue() == 0.0f);
   CHECK(animator.Inputs.contains("gone"));

   // The Animator's speed scales the graph's time; paused, it stands still.
   animator.Speed = 0.5f;
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(2.5f, 1e-5f));
   animator.PlaybackRate = 0.0f;
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(2.5f, 1e-5f));

   // Without the graph, the Animator plays its clip again, and the instance is gone.
   animator.Graph = {};
   animation.Update(scene, 0.0f);
   CHECK(animation.FindGraphInstance(scene, modelRoot) == nullptr);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(1.0f, 1e-5f));

   // A graph whose clip cannot be found leaves the skeleton at rest.
   const pk::AssetId missingGraph{.High = 9, .Low = 10};
   assets.Add(missingGraph, pk::AnimationGraphAsset{.name = "Missing", .graph = pk::CompiledAnimationGraph({play}, 0, {pk::AssetId{.High = 1, .Low = 1}}, {}, {1.0f, 2.0f})});
   animator.Graph = missingGraph;
   animator.PlaybackRate = 1.0f;
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(1.0f, 1e-5f));
}


TEST_CASE("The animation system gives a graph's clip inputs the Animator's clips", "[Scene][animation]") {
   pk::ImportedModel imported = ImportSkinnedLeg();
   const pk::AssetId clipId = imported.clips[0].id;
   const pk::AssetId graphId{.High = 9, .Low = 9};
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   assets.Add(imported.skeletons[0].id, std::move(imported.skeletons[0].asset));
   assets.Add(clipId, std::move(imported.clips[0].asset));
   // A Play Clip of the clip input "lift", which has no default, at twice its speed.
   const pk::AnimationGraphNode play{.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 0, .state = 0};
   assets.Add(graphId, pk::AnimationGraphAsset{.name = "Graph", .graph = pk::CompiledAnimationGraph({play}, 0, {pk::AssetId{}}, {}, {2.0f}, {"lift"})});

   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, imported.model.asset);
   const pk::Entity root = pk::FindAnimatedSkeleton(scene, modelRoot);
   REQUIRE_FALSE(root.IsNull());
   pk::Animator& animator = scene.Get<pk::Animator>(modelRoot);
   animator.Graph = graphId;
   const pk::SkeletonPose& pose = scene.Get<pk::SkeletonPose>(root);
   pk::JobPool jobs;
   pk::AnimationSystem animation(assets, jobs);
   animation.LoadAssets(scene);

   // With no clip for the input, the skeleton stands at rest (the hip at y = 1).
   animation.Update(scene, 0.5f);
   REQUIRE(pose.ModelPose.size() == 2);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(1.0f, 1e-5f));

   // Given the leg's clip, half a second of it at double speed is halfway: the hip is at y = 2.
   animator.ClipInputs = {{"lift", clipId}, {"gone", clipId}};
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(2.0f, 1e-5f));
   const pk::AnimationGraphInstance* instance = animation.FindGraphInstance(scene, modelRoot);
   REQUIRE(instance != nullptr);
   CHECK(instance->GetClips()[0] == clipId);

   // A clip that cannot be loaded leaves it at rest again, once the load has failed (until then,
   // the clip it had keeps playing). LoadAssets waits for the Animator's clips.
   animator.ClipInputs["lift"] = pk::AssetId{.High = 1, .Low = 1};
   animation.LoadAssets(scene);
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(1.0f, 1e-5f));
}


TEST_CASE("The animation system reports root motion and events, and can move entities by it", "[Scene][animation]") {
   // The hip's rise becomes root motion, a metre a second, and the clip has an event halfway.
   pk::ModelImportSettings settings;
   settings.rootMotion = {.joint = "Hip", .mask = {.translationAxes = {false, true, false}, .rotation = pk::RootMotionRotation::None}};
   settings.clips["Lift"].events = {{.name = "Halfway", .time = 1.0f}};
   pk::ImportedModel imported = ImportSkinnedLeg(settings);
   const pk::AssetId clipId = imported.clips[0].id;
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   assets.Add(imported.skeletons[0].id, std::move(imported.skeletons[0].asset));
   assets.Add(clipId, std::move(imported.clips[0].asset));
   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, imported.model.asset);
   REQUIRE(scene.Has<pk::Animator>(modelRoot));
   pk::Animator& animator = scene.Get<pk::Animator>(modelRoot);
   // The skeleton hangs from Root, below the model's root entity, which root motion moves.
   const pk::Entity root = pk::FindAnimatedSkeleton(scene, modelRoot);
   REQUIRE_FALSE(root.IsNull());
   const pk::SkeletonPose& pose = scene.Get<pk::SkeletonPose>(root);
   pk::JobPool jobs;
   pk::AnimationSystem animation(assets, jobs);
   animation.LoadAssets(scene);

   // The hip stays where it started relative to the skeleton, and the model rises instead,
   // taking the skeleton with it.
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(animator.RootMotion.translation), WithinAbs(0.5f, 1e-5f));
   CHECK_THAT(rtm::vector_get_y(pose.ModelPose[0].translation), WithinAbs(1.0f, 1e-5f));
   CHECK(animator.Events.empty());
   animation.ApplyRootMotion(scene);
   CHECK_THAT(rtm::vector_get_y(scene.Get<pk::Transform>(modelRoot).Translation), WithinAbs(0.5f, 1e-5f));
   CHECK_THAT(rtm::vector_get_y(scene.Get<pk::Transform>(root).Translation), WithinAbs(0.0f, 1e-6f));

   animation.Update(scene, 1.0f);
   REQUIRE(animator.Events.size() == 1);
   CHECK(animator.Events[0].name == "Halfway");
   CHECK(animator.Events[0].clip == clipId);
   animation.ApplyRootMotion(scene);
   CHECK_THAT(rtm::vector_get_y(scene.Get<pk::Transform>(modelRoot).Translation), WithinAbs(1.5f, 1e-5f));

   // Looping carries on upwards rather than dropping back: from 1.5 s round to 0.5 s is a metre.
   animation.Update(scene, 1.0f);
   CHECK_THAT(animator.Time, WithinAbs(0.25f, 1e-5f));
   CHECK_THAT(rtm::vector_get_y(animator.RootMotion.translation), WithinAbs(1.0f, 1e-5f));

   // Scrubbing moves the time without moving the character or firing events.
   animator.PlaybackRate = 0.0f;
   animator.Time = 0.75f;
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(animator.RootMotion.translation), WithinAbs(0.0f, 1e-6f));
   CHECK(animator.Events.empty());

   // Paused, the model is left exactly where it is.
   const pk::Transform before = scene.Get<pk::Transform>(modelRoot);
   animation.ApplyRootMotion(scene);
   CHECK(rtm::vector_all_equal3(scene.Get<pk::Transform>(modelRoot).Translation, before.Translation));
   CHECK(rtm::quat_get_w(scene.Get<pk::Transform>(modelRoot).Rotation) == rtm::quat_get_w(before.Rotation));

   // With root motion not applied, it is still reported, for gameplay to use, but the model is
   // not moved by it.
   animator.PlaybackRate = 1.0f;
   animator.IsRootMotionApplied = false;
   animation.Update(scene, 0.5f);
   CHECK_THAT(rtm::vector_get_y(animator.RootMotion.translation), WithinAbs(0.5f, 1e-5f));
   animation.ApplyRootMotion(scene);
   CHECK(rtm::vector_all_equal3(scene.Get<pk::Transform>(modelRoot).Translation, before.Translation));
}


TEST_CASE("The animation system warps root motion to reach an Animator's warp target", "[Scene][animation][warping]") {
   // The hip rises a metre a second for two seconds, all of it a warp window.
   pk::ModelImportSettings settings;
   settings.rootMotion = {.joint = "Hip", .mask = {.translationAxes = {false, true, false}, .rotation = pk::RootMotionRotation::None}};
   settings.clips["Lift"].warpWindows = {{.name = "Top", .startTime = 0.0f, .endTime = 2.0f}};
   pk::ImportedModel imported = ImportSkinnedLeg(settings);
   REQUIRE(imported.clips[0].asset.clip.GetWarpWindows().size() == 1);
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   assets.Add(imported.skeletons[0].id, std::move(imported.skeletons[0].asset));
   assets.Add(imported.clips[0].id, std::move(imported.clips[0].asset));
   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, imported.model.asset);
   pk::Animator& animator = scene.Get<pk::Animator>(modelRoot);
   animator.IsLooping = false;
   // The skeleton's entity is turned and moved within the character, so the target, which is
   // the character's, must be taken to where the skeleton's entity should then be.
   const pk::Entity root = pk::FindAnimatedSkeleton(scene, modelRoot);
   scene.Get<pk::Transform>(root) = {.Translation = rtm::vector_set(0.3f, 0.0f, 0.0f), .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 1.2f)};
   pk::JobPool jobs;
   pk::AnimationSystem animation(assets, jobs);
   animation.LoadAssets(scene);

   // A ledge 3 m up and a metre to the side, facing a little to the left: the clip rises only 2 m,
   // and never sideways or turning.
   const rtm::quatf facing = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.5f);
   animator.WarpTargets["Top"] = {.Translation = rtm::vector_set(1.0f, 3.0f, 0.0f), .Rotation = facing};
   for (int step = 0; step < 4; ++step) {
      animation.Update(scene, 0.5f);
      animation.ApplyRootMotion(scene);
   }
   const pk::Transform& arrived = scene.Get<pk::Transform>(modelRoot);
   CHECK_THAT(rtm::vector_get_x(arrived.Translation), WithinAbs(1.0f, 1e-4f));
   CHECK_THAT(rtm::vector_get_y(arrived.Translation), WithinAbs(3.0f, 1e-4f));
   CHECK_THAT(rtm::vector_get_z(arrived.Translation), WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(std::abs(rtm::vector_dot(rtm::quat_to_vector(arrived.Rotation), rtm::quat_to_vector(facing))), WithinAbs(1.0f, 1e-5f));

   // Without a target of the window's name, the clip plays as authored.
   animator.WarpTargets.clear();
   animator.Time = 0.0f;
   scene.Get<pk::Transform>(modelRoot) = {};
   animation.Update(scene, 0.0f);
   for (int step = 0; step < 4; ++step) {
      animation.Update(scene, 0.5f);
      animation.ApplyRootMotion(scene);
   }
   CHECK_THAT(rtm::vector_get_y(scene.Get<pk::Transform>(modelRoot).Translation), WithinAbs(2.0f, 1e-4f));
}


TEST_CASE("Root motion is taken from the skeleton's space to the Animator's", "[Scene][animation]") {
   // Character     the Animator
   //  └ Mount      turned 90 degrees about y, 1 m along x
   //     └ Armature  the SkeletonPose: lying on its back (-90 degrees about x), in
   //                 centimetres, 2 m along z
   //
   // The skeleton hangs from the Armature, so its root motion is in the Armature's space,
   // where -y is the Mount's +z (and so the Character's +x) and z is up.
   pk::Scene scene;
   const pk::Entity character = scene.CreateEntity("Character");
   scene.Get<pk::Transform>(character).Translation = rtm::vector_set(5.0f, 0.0f, 0.0f);
   const pk::Entity mount = scene.CreateEntity("Mount", character);
   scene.Get<pk::Transform>(mount) = {.Translation = rtm::vector_set(1.0f, 0.0f, 0.0f), .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), std::numbers::pi_v<float> / 2.0f)};
   const pk::Entity armature = scene.CreateEntity("Armature", mount);
   const pk::Transform armatureTransform{.Translation = rtm::vector_set(0.0f, 0.0f, 2.0f), .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -std::numbers::pi_v<float> / 2.0f), .Scale = rtm::vector_set(0.01f)};
   scene.Get<pk::Transform>(armature) = armatureTransform;
   scene.Add<pk::SkeletonPose>(armature);

   scene.Add<pk::Animator>(character);
   pk::Animator& animator = scene.Get<pk::Animator>(character);
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   pk::JobPool jobs;
   pk::AnimationSystem animation(assets, jobs);
   CHECK(pk::FindAnimatedSkeleton(scene, character) == armature);

   // Moving the Character must put every point of the skeleton where moving the Armature by
   // the motion itself would have, while the Armature stays where it is relative to it.
   const auto applyAndCheck = [&](const rtm::vqvf& motion) {
      animator.RootMotion = motion;
      const pk::Transform expected = pk::CombineTransforms({.Translation = motion.translation, .Rotation = motion.rotation}, scene.ComputeWorldTransform(armature));
      animation.ApplyRootMotion(scene);
      CHECK(rtm::vector_all_equal3(scene.Get<pk::Transform>(armature).Translation, armatureTransform.Translation));
      const rtm::matrix3x4f actualMatrix = scene.ComputeWorldMatrix(armature);
      const rtm::matrix3x4f expectedMatrix = pk::MatrixFromTransform(expected);
      for (const rtm::vector4f point : {rtm::vector4f(rtm::vector_zero()), rtm::vector_set(30.0f, -10.0f, 50.0f, 0.0f)}) {
         const rtm::vector4f actual = rtm::matrix_mul_point3(point, actualMatrix);
         const rtm::vector4f wanted = rtm::matrix_mul_point3(point, expectedMatrix);
         CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(rtm::vector_get_x(wanted), 1e-4f));
         CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(rtm::vector_get_y(wanted), 1e-4f));
         CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(rtm::vector_get_z(wanted), 1e-4f));
      }
   };

   // A step forwards: 100 units (1 m) along the Armature's -y moves the Character 1 m along x.
   applyAndCheck(rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, -100.0f, 0.0f), rtm::vector_set(1.0f)));
   const pk::Transform& characterTransform = scene.Get<pk::Transform>(character);
   CHECK_THAT(rtm::vector_get_x(characterTransform.Translation), WithinAbs(6.0f, 1e-4f));
   CHECK_THAT(rtm::vector_get_y(characterTransform.Translation), WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(rtm::vector_get_z(characterTransform.Translation), WithinAbs(0.0f, 1e-4f));

   // A turn about the Armature's up (its z) while stepping sideways: the skeleton turns about
   // its own origin rather than the Character's, and the Character keeps its scale.
   applyAndCheck(rtm::vqv_set(rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), 0.7f), rtm::vector_set(10.0f, 0.0f, 0.0f), rtm::vector_set(1.0f)));
   CHECK_THAT(rtm::vector_get_x(scene.Get<pk::Transform>(character).Scale), WithinAbs(1.0f, 1e-5f));
   // The turn is about the Character's up, so it stays upright.
   const rtm::vector4f characterUp = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 1.0f, 0.0f), scene.Get<pk::Transform>(character).Rotation);
   CHECK_THAT(rtm::vector_get_y(characterUp), WithinAbs(1.0f, 1e-5f));

   // Without a skeleton below it, the motion is applied to the Animator's entity unchanged.
   scene.Remove<pk::SkeletonPose>(armature);
   scene.Get<pk::Transform>(character) = {};
   animator.RootMotion = rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 0.0f, 100.0f), rtm::vector_set(1.0f));
   animation.ApplyRootMotion(scene);
   CHECK_THAT(rtm::vector_get_z(scene.Get<pk::Transform>(character).Translation), WithinAbs(100.0f, 1e-4f));
}


TEST_CASE("The animation system gives a graph's IK nodes their targets in the skeleton's space", "[Scene][animation][ik]") {
   pk::ImportedModel imported = ImportSkinnedLeg();
   const pk::AssetId clipId = imported.clips[0].id;
   const pk::AssetId graphId{.High = 9, .Low = 9};
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   assets.Add(imported.skeletons[0].id, std::move(imported.skeletons[0].asset));
   assets.Add(clipId, std::move(imported.clips[0].asset));
   // The leg held at the start of its clip (a speed of 0, constant slot 0), and a FABRIK from
   // the hip to the knee over it, at a weight of 1 (slot 1), reaching for the position of the
   // target input "reach", from a Target Transform (slots 2 to 4, and its rotation 5 to 8). With
   // one bone, FABRIK simply points the hip at the target.
   const pk::AnimationGraphNode play{.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 0, .state = 0};
   const pk::AnimationGraphNode ik{.kind = pk::AnimationNodeKind::IK, .value = 1, .inputs = {0, pk::NoAnimationNode}, .ik = 0};
   const pk::AnimationIK fabrik{.solver = pk::IKSolverKind::Fabrik, .joints = {"Hip", "Knee"}, .position = {.slot = 2, .target = 0}};
   const std::vector<float> constants = {0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
   assets.Add(graphId, pk::AnimationGraphAsset{.name = "Reach", .graph = pk::CompiledAnimationGraph({play, ik}, 1, {clipId}, {}, constants, {}, {}, {}, {}, {fabrik}, {"reach"}, {}, {{.target = 0, .position = 2, .rotation = 5}})});

   // The character is turned and scaled to centimetres, so a target taken into the skeleton's
   // space without them would point the leg the wrong way.
   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, imported.model.asset);
   scene.Get<pk::Transform>(modelRoot) = {.Translation = rtm::vector_set(3.0f, 0.0f, -2.0f), .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 1.1f), .Scale = rtm::vector_set(0.01f)};
   const pk::Entity root = pk::FindAnimatedSkeleton(scene, modelRoot);
   REQUIRE_FALSE(root.IsNull());
   const pk::Entity target = scene.CreateEntity("Target");
   scene.Get<pk::Transform>(target).Translation = rtm::vector_set(4.0f, 1.0f, -2.5f);
   pk::Animator& animator = scene.Get<pk::Animator>(modelRoot);
   animator.Graph = graphId;
   animator.Targets["reach"] = scene.Get<const pk::Id>(target);
   const pk::SkeletonPose& pose = scene.Get<pk::SkeletonPose>(root);

   pk::JobPool jobs;
   pk::AnimationSystem animation(assets, jobs);
   animation.LoadAssets(scene);
   // The hip to knee direction in world space, after an update.
   const auto legDirection = [&] {
      animation.Update(scene, 0.0f);
      scene.UpdateWorldTransforms();
      REQUIRE(pose.ModelPose.size() == 2);
      const rtm::matrix3x4f& toWorld = scene.Get<pk::WorldTransform>(root).Matrix;
      const rtm::vector4f hip = rtm::matrix_mul_point3(pose.ModelPose[0].translation, toWorld);
      const rtm::vector4f knee = rtm::matrix_mul_point3(pose.ModelPose[1].translation, toWorld);
      return std::pair(hip, rtm::vector_normalize3(rtm::vector_sub(knee, hip)));
   };
   const auto checkPointsAt = [&](const rtm::vector4f& point) {
      const auto [hip, direction] = legDirection();
      const rtm::vector4f wanted = rtm::vector_normalize3(rtm::vector_sub(point, hip));
      CHECK(rtm::vector_distance3(direction, wanted) < 1e-4f);
   };

   checkPointsAt(rtm::vector_set(4.0f, 1.0f, -2.5f));
   // The target is followed as it moves, before the world transforms are next updated.
   scene.Get<pk::Transform>(target).Translation = rtm::vector_set(2.0f, -1.0f, -1.0f);
   checkPointsAt(rtm::vector_set(2.0f, -1.0f, -1.0f));

   // Tools see the solved chain in world space.
   const std::vector<pk::IKDebugChain> chains = animation.InspectIK(scene, modelRoot);
   REQUIRE(chains.size() == 1);
   REQUIRE(chains[0].joints.size() == 2);
   CHECK(rtm::vector_distance3(chains[0].target, rtm::vector_set(2.0f, -1.0f, -1.0f)) < 1e-4f);
   CHECK_FALSE(chains[0].isReached);

   // A fixed transform from gameplay takes precedence over the entity.
   animator.TargetTransforms["reach"] = {.Translation = rtm::vector_set(3.0f, 5.0f, -2.0f)};
   checkPointsAt(rtm::vector_set(3.0f, 5.0f, -2.0f));
   animator.TargetTransforms.clear();

   // With its entity gone, the target is no more, and the leg hangs down as the clip has it.
   scene.DestroyEntity(target);
   const auto [hip, direction] = legDirection();
   CHECK(rtm::vector_distance3(direction, rtm::vector_set(0.0f, -1.0f, 0.0f)) < 1e-4f);
   CHECK(animation.InspectIK(scene, modelRoot).empty());
}


TEST_CASE("An Animator's Vector3 input values reach its graph, in the skeleton's space", "[Scene][animation][ik]") {
   pk::ImportedModel imported = ImportSkinnedLeg();
   const pk::AssetId clipId = imported.clips[0].id;
   const pk::AssetId graphId{.High = 9, .Low = 10};
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   assets.Add(imported.skeletons[0].id, std::move(imported.skeletons[0].asset));
   assets.Add(clipId, std::move(imported.clips[0].asset));
   // As above, but the FABRIK reaches for the Vector3 input "point" (slots 0 to 2), whose default
   // is a point below the hip, in the skeleton's space.
   const pk::AnimationGraphNode play{.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 3, .state = 0};
   const pk::AnimationGraphNode ik{.kind = pk::AnimationNodeKind::IK, .value = 4, .inputs = {0, pk::NoAnimationNode}, .ik = 0};
   const pk::AnimationIK fabrik{.solver = pk::IKSolverKind::Fabrik, .joints = {"Hip", "Knee"}, .position = {.slot = 0}};
   const pk::AnimationVectorInput point{.name = "point", .defaultValue = {0.0f, -100.0f, 0.0f, 0.0f}, .slot = 0};
   assets.Add(graphId, pk::AnimationGraphAsset{.name = "Point", .graph = pk::CompiledAnimationGraph({play, ik}, 1, {clipId}, {}, {0.0f, 1.0f}, {}, {}, {}, {}, {fabrik}, {}, {point})});

   pk::Scene scene;
   const pk::Entity modelRoot = pk::InstantiateModel(scene, imported.model.asset);
   const pk::Entity root = pk::FindAnimatedSkeleton(scene, modelRoot);
   pk::Animator& animator = scene.Get<pk::Animator>(modelRoot);
   animator.Graph = graphId;
   const pk::SkeletonPose& pose = scene.Get<pk::SkeletonPose>(root);
   pk::JobPool jobs;
   pk::AnimationSystem animation(assets, jobs);
   animation.LoadAssets(scene);
   // The hip to knee direction in the skeleton's space.
   const auto legDirection = [&] {
      animation.Update(scene, 0.0f);
      REQUIRE(pose.ModelPose.size() == 2);
      return rtm::vector_normalize3(rtm::vector_sub(pose.ModelPose[1].translation, pose.ModelPose[0].translation));
   };

   const rtm::vector4f hip = [&] {
      animation.Update(scene, 0.0f);
      return pose.ModelPose[0].translation;
   }();
   const auto checkPointsAt = [&](const rtm::vector4f& expectedPoint) {
      CHECK(rtm::vector_distance3(legDirection(), rtm::vector_normalize3(rtm::vector_sub(expectedPoint, hip))) < 1e-4f);
   };
   checkPointsAt(rtm::vector_set(0.0f, -100.0f, 0.0f));
   // The Animator's value, in the skeleton's space, overrides the graph's default.
   const rtm::vector4f wanted = rtm::vector_add(hip, rtm::vector_set(50.0f, 0.0f, 50.0f));
   animator.Vector3Inputs["point"] = wanted;
   checkPointsAt(wanted);
   animator.Vector3Inputs.clear();
   checkPointsAt(rtm::vector_set(0.0f, -100.0f, 0.0f));
}


TEST_CASE("An Animator plays the nearest skeleton at or below it that no other Animator plays", "[Scene][animation]") {
   // Rider          Animator
   //  ├ Saddle
   //  │  └ Horse    Animator
   //  │     └ HorseArmature  SkeletonPose
   //  └ RiderArmature        SkeletonPose
   pk::Scene scene;
   const pk::Entity rider = scene.CreateEntity("Rider");
   const pk::Entity saddle = scene.CreateEntity("Saddle", rider);
   const pk::Entity horse = scene.CreateEntity("Horse", saddle);
   const pk::Entity horseArmature = scene.CreateEntity("HorseArmature", horse);
   const pk::Entity riderArmature = scene.CreateEntity("RiderArmature", rider);
   scene.Add<pk::Animator>(rider);
   scene.Add<pk::Animator>(horse);
   scene.Add<pk::SkeletonPose>(horseArmature);
   scene.Add<pk::SkeletonPose>(riderArmature);

   // The search goes depth-first, but not below the horse, which has its own Animator.
   CHECK(pk::FindAnimatedSkeleton(scene, rider) == riderArmature);
   CHECK(pk::FindAnimatedSkeleton(scene, horse) == horseArmature);
   // A skeleton on the Animator's own entity comes first.
   scene.Add<pk::SkeletonPose>(rider);
   CHECK(pk::FindAnimatedSkeleton(scene, rider) == rider);
   // With none, there is nothing to play.
   CHECK(pk::FindAnimatedSkeleton(scene, saddle).IsNull());
}
