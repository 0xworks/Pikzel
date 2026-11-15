#include "Pikzel/Scene/CameraSystem.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Scene.h"

#include <catch2/catch_test_macros.hpp>

namespace pk = Pikzel;

namespace {

pk::Entity AddCamera(pk::Scene& scene, const char* name, const bool isPrimary = false) {
   const pk::Entity entity = scene.CreateEntity(name);
   scene.Add<pk::Camera>(entity, pk::Camera{.IsPrimary = isPrimary});
   return entity;
}

}


TEST_CASE("The primary camera is the one marked, or the only one", "[scene][camera]") {
   pk::Scene scene;
   CHECK(pk::FindPrimaryCamera(scene).IsNull());

   // One camera is the primary camera whether or not it is marked.
   const pk::Entity first = AddCamera(scene, "First");
   CHECK(pk::FindPrimaryCamera(scene) == first);

   // A marked camera beats an unmarked one, whichever came first.
   const pk::Entity second = AddCamera(scene, "Second", true);
   CHECK(pk::FindPrimaryCamera(scene) == second);
   CHECK(pk::CountPrimaryCameras(scene) == 1);

   // Two marked cameras tie, and the tie goes to the same camera every time.
   scene.Get<pk::Camera>(first).IsPrimary = true;
   CHECK(pk::CountPrimaryCameras(scene) == 2);
   const pk::Entity tied = pk::FindPrimaryCamera(scene);
   CHECK((tied == first || tied == second));
   CHECK(pk::FindPrimaryCamera(scene) == tied);
}


TEST_CASE("Without pushed cameras, the active camera is the primary camera", "[scene][camera]") {
   pk::Scene scene;
   const pk::CameraSystem cameras;
   CHECK(cameras.GetActiveCamera(scene).IsNull());

   const pk::Entity primary = AddCamera(scene, "Primary", true);
   AddCamera(scene, "Other");
   CHECK(cameras.GetActiveCamera(scene) == primary);
}


TEST_CASE("The most recently pushed camera is active until it is removed", "[scene][camera]") {
   pk::Scene scene;
   pk::CameraSystem cameras;
   const pk::Entity gameplay = AddCamera(scene, "Gameplay", true);
   const pk::Entity cutscene = AddCamera(scene, "Cutscene");

   cameras.Push(cutscene);
   CHECK(cameras.GetActiveCamera(scene) == cutscene);
   cameras.Remove(cutscene);
   CHECK(cameras.GetActiveCamera(scene) == gameplay);

   // Removing a camera that is not pushed changes nothing.
   cameras.Remove(cutscene);
   CHECK(cameras.GetStack().empty());
}


TEST_CASE("Cameras removed out of order leave the most recent request active", "[scene][camera]") {
   pk::Scene scene;
   pk::CameraSystem cameras;
   const pk::Entity gameplay = AddCamera(scene, "Gameplay", true);
   const pk::Entity vehicle = AddCamera(scene, "Vehicle");
   const pk::Entity cutscene = AddCamera(scene, "Cutscene");

   // The player gets into a vehicle, a cutscene starts, and the player leaves the vehicle while
   // it plays: the cutscene keeps the view.
   cameras.Push(vehicle);
   cameras.Push(cutscene);
   cameras.Remove(vehicle);
   CHECK(cameras.GetActiveCamera(scene) == cutscene);

   cameras.Remove(cutscene);
   CHECK(cameras.GetActiveCamera(scene) == gameplay);
}


TEST_CASE("Pushing a camera again moves it to the top", "[scene][camera]") {
   pk::Scene scene;
   pk::CameraSystem cameras;
   const pk::Entity a = AddCamera(scene, "A");
   const pk::Entity b = AddCamera(scene, "B");

   cameras.Push(a);
   cameras.Push(b);
   cameras.Push(a);
   CHECK(cameras.GetActiveCamera(scene) == a);
   CHECK(cameras.GetStack().size() == 2);

   // One removal withdraws it entirely, rather than uncovering an older push of it.
   cameras.Remove(a);
   CHECK(cameras.GetActiveCamera(scene) == b);
}


TEST_CASE("Pushed cameras that were destroyed or lost their Camera are passed over", "[scene][camera]") {
   pk::Scene scene;
   pk::CameraSystem cameras;
   const pk::Entity primary = AddCamera(scene, "Primary", true);
   const pk::Entity lower = AddCamera(scene, "Lower");
   const pk::Entity destroyed = AddCamera(scene, "Destroyed");
   const pk::Entity stripped = AddCamera(scene, "Stripped");

   cameras.Push(lower);
   cameras.Push(destroyed);
   cameras.Push(stripped);
   scene.DestroyEntity(destroyed);
   scene.Remove<pk::Camera>(stripped);
   CHECK(cameras.GetActiveCamera(scene) == lower);

   cameras.Clear();
   CHECK(cameras.GetActiveCamera(scene) == primary);
}
