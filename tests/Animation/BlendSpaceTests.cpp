#include "Pikzel/Animation/BlendSpace.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


// Each sample's weight, with those not listed at 0.
std::vector<float> ToDense(const pk::BlendSpaceWeights& weights, const std::size_t sampleCount) {
   std::vector<float> dense(sampleCount, 0.0f);
   for (const pk::BlendSpaceWeight& weight : weights.Get()) {
      REQUIRE(weight.sample < sampleCount);
      dense[weight.sample] += weight.weight;
   }
   return dense;
}


void CheckSumsToOne(const pk::BlendSpaceWeights& weights) {
   float total = 0.0f;
   for (const pk::BlendSpaceWeight& weight : weights.Get()) {
      CHECK(weight.weight >= 0.0f);
      total += weight.weight;
   }
   CHECK_THAT(total, WithinAbs(1.0f, s_Tolerance));
}


// Where the weights put the point: the samples' positions blended by them. Inside the
// triangulation this is the point itself.
std::array<float, 2> Reconstruct(const std::span<const std::array<float, 2>> positions, const pk::BlendSpaceWeights& weights) {
   std::array<float, 2> point = {};
   for (const pk::BlendSpaceWeight& weight : weights.Get()) {
      point[0] += weight.weight * positions[weight.sample][0];
      point[1] += weight.weight * positions[weight.sample][1];
   }
   return point;
}

}


TEST_CASE("A 1D blend space blends the two samples around the point", "[animation][blendspace]") {
   const std::array positions = {-1.0f, 0.0f, 2.0f, 6.0f};

   SECTION("Exact at each sample") {
      for (std::size_t i = 0; i < positions.size(); ++i) {
         const std::vector<float> weights = ToDense(pk::ComputeBlendSpaceWeights(positions, positions[i]), positions.size());
         for (std::size_t j = 0; j < positions.size(); ++j) {
            CHECK_THAT(weights[j], WithinAbs(i == j ? 1.0f : 0.0f, s_Tolerance));
         }
      }
   }

   SECTION("Linear between neighbours") {
      const pk::BlendSpaceWeights weights = pk::ComputeBlendSpaceWeights(positions, 0.5f);
      CheckSumsToOne(weights);
      const std::vector<float> dense = ToDense(weights, positions.size());
      CHECK_THAT(dense[1], WithinAbs(0.75f, s_Tolerance));
      CHECK_THAT(dense[2], WithinAbs(0.25f, s_Tolerance));
   }

   SECTION("Beyond the ends gives the end samples") {
      CHECK(ToDense(pk::ComputeBlendSpaceWeights(positions, -5.0f), positions.size()) == std::vector{1.0f, 0.0f, 0.0f, 0.0f});
      CHECK(ToDense(pk::ComputeBlendSpaceWeights(positions, 100.0f), positions.size()) == std::vector{0.0f, 0.0f, 0.0f, 1.0f});
   }

   SECTION("NaN gives the first sample") {
      CHECK(ToDense(pk::ComputeBlendSpaceWeights(positions, std::numeric_limits<float>::quiet_NaN()), positions.size()) == std::vector{1.0f, 0.0f, 0.0f, 0.0f});
   }

   SECTION("One sample, or none") {
      const std::array one = {3.0f};
      CHECK(ToDense(pk::ComputeBlendSpaceWeights(one, -10.0f), 1) == std::vector{1.0f});
      CHECK(pk::ComputeBlendSpaceWeights(std::span<const float>(), 0.0f).count == 0);
   }
}


TEST_CASE("A 2D blend space is triangulated so that no sample is inside a triangle's circumcircle", "[animation][blendspace]") {
   // A square with a point near one corner, and some scattered points.
   std::vector<std::array<float, 2>> positions = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}, {0.2f, 0.3f}, {0.7f, 0.4f}, {0.5f, 0.9f}};
   const pk::BlendSpaceTriangulation triangulation = pk::TriangulateBlendSpace(positions);

   // n points with h on the hull make 2n - 2 - h triangles: here 7 points, 4 on the hull.
   CHECK(triangulation.triangles.size() == 8);
   CHECK(triangulation.edges.size() == 4);

   for (const std::array<uint32_t, 3>& triangle : triangulation.triangles) {
      const auto& a = positions[triangle[0]];
      const auto& b = positions[triangle[1]];
      const auto& c = positions[triangle[2]];
      // Anticlockwise, with area.
      CHECK((b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]) > 0.0f);
      for (uint32_t sample = 0; sample < positions.size(); ++sample) {
         if (sample == triangle[0] || sample == triangle[1] || sample == triangle[2]) {
            continue;
         }
         const auto& d = positions[sample];
         const double adx = a[0] - d[0], ady = a[1] - d[1];
         const double bdx = b[0] - d[0], bdy = b[1] - d[1];
         const double cdx = c[0] - d[0], cdy = c[1] - d[1];
         const double determinant = (adx * adx + ady * ady) * (bdx * cdy - cdx * bdy) - (bdx * bdx + bdy * bdy) * (adx * cdy - cdx * ady) + (cdx * cdx + cdy * cdy) * (adx * bdy - bdx * ady);
         CHECK(determinant <= 1e-6);
      }
   }
}


TEST_CASE("A 2D blend space blends by barycentric coordinates", "[animation][blendspace]") {
   // Axes in very different units, as speed and direction often are.
   const std::vector<std::array<float, 2>> positions = {{0.0f, -180.0f}, {0.0f, 180.0f}, {4.0f, -180.0f}, {4.0f, 180.0f}, {2.0f, 0.0f}};
   const pk::BlendSpaceTriangulation triangulation = pk::TriangulateBlendSpace(positions);
   REQUIRE(triangulation.triangles.size() == 4);

   SECTION("Exact at each sample") {
      for (std::size_t i = 0; i < positions.size(); ++i) {
         const std::vector<float> weights = ToDense(pk::ComputeBlendSpaceWeights(positions, triangulation, positions[i]), positions.size());
         for (std::size_t j = 0; j < positions.size(); ++j) {
            CHECK_THAT(weights[j], WithinAbs(i == j ? 1.0f : 0.0f, s_Tolerance));
         }
      }
   }

   SECTION("Inside, weights sum to one, are not negative, and reproduce the point") {
      std::mt19937 random(1);
      std::uniform_real_distribution<float> x(0.0f, 4.0f);
      std::uniform_real_distribution<float> y(-180.0f, 180.0f);
      for (int i = 0; i < 200; ++i) {
         const std::array point = {x(random), y(random)};
         const pk::BlendSpaceWeights weights = pk::ComputeBlendSpaceWeights(positions, triangulation, point);
         CHECK(weights.count == 3);
         CheckSumsToOne(weights);
         const std::array<float, 2> reconstructed = Reconstruct(positions, weights);
         CHECK_THAT(reconstructed[0], WithinAbs(point[0], 1e-4f));
         CHECK_THAT(reconstructed[1], WithinAbs(point[1], 1e-2f));
      }
   }

   SECTION("Outside, the point is moved to the nearest outer edge") {
      const pk::BlendSpaceWeights weights = pk::ComputeBlendSpaceWeights(positions, triangulation, {6.0f, 90.0f});
      CHECK(weights.count == 2);
      CheckSumsToOne(weights);
      // Onto the edge at speed 4, three quarters of the way up it.
      const std::vector<float> dense = ToDense(weights, positions.size());
      CHECK_THAT(dense[2], WithinAbs(0.25f, s_Tolerance));
      CHECK_THAT(dense[3], WithinAbs(0.75f, s_Tolerance));
   }

   SECTION("Beyond a corner gives the corner") {
      const std::vector<float> weights = ToDense(pk::ComputeBlendSpaceWeights(positions, triangulation, {-1.0f, -500.0f}), positions.size());
      CHECK_THAT(weights[0], WithinAbs(1.0f, s_Tolerance));
   }
}


TEST_CASE("A 2D blend space of samples on one line blends along it", "[animation][blendspace]") {
   // Out of order along the line.
   const std::vector<std::array<float, 2>> positions = {{2.0f, 2.0f}, {0.0f, 0.0f}, {3.0f, 3.0f}, {1.0f, 1.0f}};
   const pk::BlendSpaceTriangulation triangulation = pk::TriangulateBlendSpace(positions);
   CHECK(triangulation.triangles.empty());
   CHECK(triangulation.edges.size() == 3);

   SECTION("Between neighbours") {
      const pk::BlendSpaceWeights weights = pk::ComputeBlendSpaceWeights(positions, triangulation, {1.5f, 1.5f});
      CheckSumsToOne(weights);
      const std::vector<float> dense = ToDense(weights, positions.size());
      CHECK_THAT(dense[3], WithinAbs(0.5f, s_Tolerance));
      CHECK_THAT(dense[0], WithinAbs(0.5f, s_Tolerance));
   }

   SECTION("Off the line, onto the nearest point on it") {
      const std::vector<float> dense = ToDense(pk::ComputeBlendSpaceWeights(positions, triangulation, {0.0f, 2.0f}), positions.size());
      CHECK_THAT(dense[3], WithinAbs(1.0f, s_Tolerance));
   }

   SECTION("Beyond the end") {
      const std::vector<float> dense = ToDense(pk::ComputeBlendSpaceWeights(positions, triangulation, {10.0f, 10.0f}), positions.size());
      CHECK_THAT(dense[2], WithinAbs(1.0f, s_Tolerance));
   }
}


TEST_CASE("A 2D blend space of one or two samples", "[animation][blendspace]") {
   const std::vector<std::array<float, 2>> one = {{1.0f, 2.0f}};
   const pk::BlendSpaceTriangulation oneTriangulation = pk::TriangulateBlendSpace(one);
   CHECK(oneTriangulation.triangles.empty());
   CHECK(oneTriangulation.edges.empty());
   CHECK(ToDense(pk::ComputeBlendSpaceWeights(one, oneTriangulation, {5.0f, 5.0f}), 1) == std::vector{1.0f});

   const std::vector<std::array<float, 2>> two = {{0.0f, 0.0f}, {0.0f, 2.0f}};
   const pk::BlendSpaceTriangulation twoTriangulation = pk::TriangulateBlendSpace(two);
   CHECK(twoTriangulation.edges.size() == 1);
   const std::vector<float> dense = ToDense(pk::ComputeBlendSpaceWeights(two, twoTriangulation, {3.0f, 0.5f}), 2);
   CHECK_THAT(dense[0], WithinAbs(0.75f, s_Tolerance));
   CHECK_THAT(dense[1], WithinAbs(0.25f, s_Tolerance));
}
