#include "PhysicsTestUtils.h"

#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/Components/Transform.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <vector>

namespace pk = Pikzel;

// Box3D steps on the job pool a PhysicsWorld is given (see "Threading" in PhysicsWorld.h).

namespace {

// Stacks of boxes on a floor, offset a little from each other so that they topple and pile into
// each other: plenty of contacts, islands that merge and split, and bodies falling asleep, which
// is where a step spends its time and where threads would disagree if anything depended on them.
std::vector<pk::Entity> AddStacks(PhysicsFixture& fixture, const int stacksPerSide, const int height) {
   fixture.AddGround();
   std::vector<pk::Entity> boxes;
   for (int x = 0; x < stacksPerSide; ++x) {
      for (int z = 0; z < stacksPerSide; ++z) {
         for (int y = 0; y < height; ++y) {
            const float lean = 0.15f * static_cast<float>(y % 3);
            const rtm::vector4f position = rtm::vector_set(1.1f * static_cast<float>(x - stacksPerSide / 2) + lean, 0.5f + 1.05f * static_cast<float>(y), 1.1f * static_cast<float>(z - stacksPerSide / 2) - lean);
            boxes.push_back(fixture.AddDynamicBox(position));
         }
      }
   }
   return boxes;
}


// Every box's position and rotation, as the bits of their floats.
std::vector<std::array<float, 7>> GetPlacements(const PhysicsFixture& fixture, const std::vector<pk::Entity>& boxes) {
   std::vector<std::array<float, 7>> placements;
   placements.reserve(boxes.size());
   for (const pk::Entity box : boxes) {
      const pk::Transform& transform = fixture.scene.Get<pk::Transform>(box);
      std::array<float, 7> placement{};
      rtm::vector_store3(transform.Translation, placement.data());
      rtm::quat_store(transform.Rotation, placement.data() + 3);
      placements.push_back(placement);
   }
   return placements;
}

}


TEST_CASE("Physics gives exactly the same results on any number of threads", "[physics][jobs]") {
   // Bit for bit, not within a tolerance: Box3D orders its work by when bodies were created, not
   // by which thread did it, so the thread count must make no difference at all.
   std::vector<std::array<float, 7>> reference;
   {
      PhysicsFixture fixture;
      const std::vector<pk::Entity> boxes = AddStacks(fixture, 6, 6);
      fixture.Simulate(3.0f);
      reference = GetPlacements(fixture, boxes);
   }

   const uint32_t threadCount = GENERATE(1u, 3u, 8u);
   CAPTURE(threadCount);
   PhysicsFixture fixture(threadCount);
   const std::vector<pk::Entity> boxes = AddStacks(fixture, 6, 6);
   const std::vector<std::array<float, 7>> start = GetPlacements(fixture, boxes);
   fixture.Simulate(3.0f);
   const std::vector<std::array<float, 7>> placements = GetPlacements(fixture, boxes);

   // The stacks did topple: the comparison would prove little if the boxes had stood still.
   std::size_t movedCount = 0;
   for (std::size_t i = 0; i < boxes.size(); ++i) {
      const float dx = placements[i][0] - start[i][0];
      const float dy = placements[i][1] - start[i][1];
      const float dz = placements[i][2] - start[i][2];
      movedCount += dx * dx + dy * dy + dz * dz > 0.1f * 0.1f ? 1 : 0;
   }
   CHECK(movedCount > boxes.size() / 4);
   CHECK(placements == reference);
}


TEST_CASE("Physics stepping speed with and without workers", "[.][physics][benchmark]") {
   // Hidden: run it by name, in a release build, to see what the workers buy. 4,000 boxes in
   // toppling stacks, stepped for one second of simulated time. Box3D uses at most 8 of the
   // workers (see MaxStepWorkerCount in PhysicsWorld.cpp); the rest are left for other work.
   const auto measure = [](const uint32_t threadCount) {
      PhysicsFixture fixture(threadCount);
      AddStacks(fixture, 20, 10);
      // The first update builds the bodies, which is not what is being measured.
      fixture.physics.Update(fixture.scene, 0.0f);
      const auto start = std::chrono::steady_clock::now();
      fixture.Simulate(1.0f);
      const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
      return elapsed.count() / 60.0;
   };
   const double serial = measure(0);
   for (const uint32_t threadCount : {1u, 3u, 7u, pk::JobPool::GetFrameThreadCount()}) {
      const double parallel = measure(threadCount);
      WARN(std::format("Physics step, 4,000 boxes: {:.2f} ms on one thread, {:.2f} ms with {} workers ({:.1f}x)", serial, parallel, threadCount, serial / parallel));
   }
}
