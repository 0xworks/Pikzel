#include "Pikzel/IK/Fabrik.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/IK/IKMath.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace Pikzel {

namespace {

// Chains up to this long keep their positions and lengths on the stack.
constexpr std::size_t s_InlineJoints = 32;

// A chain and its target are taken to be on one line if none is further from it than this, as a
// fraction of the chain's length: well above rounding error, which would otherwise choose which way
// the chain bends, differently each frame, and well below any bend that can be seen.
constexpr float s_StraightThreshold = 1e-4f;


// The joint at its bone's length from anchor, on the line from anchor towards towards. If the two
// coincide, the line is taken from fallback instead (a direction).
rtm::vector4f
PlaceOnLine(const rtm::vector4f& anchor, const rtm::vector4f& towards, const float length, const rtm::vector4f& fallback) {
   const rtm::vector4f direction = rtm::vector_normalize3(rtm::vector_sub(towards, anchor), fallback);
   return rtm::vector_add(anchor, rtm::vector_mul(direction, length));
}


// The direction to bend a chain that is on one line with its target (see Fabrik.h), or zero if it is
// not, and so bends by itself.
rtm::vector4f
FindBendDirection(const std::span<const rtm::vector4f> positions, const rtm::quatf& rootRotation, const rtm::vector4f& target, const float totalLength) {
   const rtm::vector4f root = positions[0];
   // The line to the joint furthest from the root, as a chain folded flat may end back at the root.
   const rtm::vector4f furthest = *std::ranges::max_element(positions, {}, [&](const rtm::vector4f& position) {
      return static_cast<float>(rtm::vector_distance3(root, position));
   });
   const rtm::vector4f along = rtm::vector_normalize3(rtm::vector_sub(furthest, root));
   const auto isOnLine = [&](const rtm::vector4f& position) {
      return rtm::vector_length3(rtm::vector_cross3(rtm::vector_sub(position, root), along)) <= s_StraightThreshold * totalLength;
   };
   if (!isOnLine(target) || !std::ranges::all_of(positions, isOnLine)) {
      return rtm::vector_zero();
   }
   const auto perpendicularPart = [&](const rtm::vector4f& axis) {
      return rtm::vector_sub(axis, rtm::vector_mul(along, static_cast<float>(rtm::vector_dot3(axis, along))));
   };
   const rtm::vector4f x = rtm::quat_mul_vector3(rtm::vector_set(1.0f, 0.0f, 0.0f), rootRotation);
   const rtm::vector4f y = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 1.0f, 0.0f), rootRotation);
   return rtm::vector_normalize3(perpendicularPart(std::abs(static_cast<float>(rtm::vector_dot3(x, along))) < 0.9f ? x : y));
}


// Puts the joints between the ends on an arch from the root to target, bulging towards direction, for
// the iterations to start from. Half a wave of a sine of height h over a distance d is about
// d + (πh)² / 4d long, so the arch is about as long as the chain, L, when h is (√2 / π)√(L² − d²),
// for d near L. The iterations put right what the approximation gets wrong. The arch flattens as the
// target nears the chain's full reach, so the pose passes smoothly into the straight one.
void
Arch(const std::span<rtm::vector4f> positions, const std::span<const float> lengths, const rtm::vector4f& target, const float totalLength, const rtm::vector4f& direction) {
   constexpr float pi = std::numbers::pi_v<float>;
   const rtm::vector4f root = positions[0];
   const rtm::vector4f toTarget = rtm::vector_sub(target, root);
   const float distance = rtm::vector_length3(toTarget);
   const float height = std::numbers::sqrt2_v<float> / pi * std::sqrt(totalLength * totalLength - distance * distance);
   float length = 0.0f;
   for (std::size_t i = 1; i + 1 < positions.size(); ++i) {
      length += lengths[i - 1];
      const float fraction = length / totalLength;
      const rtm::vector4f onLine = rtm::vector_add(root, rtm::vector_mul(toTarget, fraction));
      positions[i] = rtm::vector_add(onLine, rtm::vector_mul(direction, height * std::sin(pi * fraction)));
   }
}

}


IKResult
SolveFabrik(const std::span<rtm::vqvf> chain, const FabrikSettings& settings) {
   PKZL_CORE_ASSERT(chain.size() >= 2, "FABRIK needs a chain of at least two joints");
   const std::size_t count = chain.size();

   std::array<rtm::vector4f, s_InlineJoints> inlinePositions;
   std::array<float, s_InlineJoints> inlineLengths;
   std::vector<rtm::vector4f> heapPositions;
   std::vector<float> heapLengths;
   std::span<rtm::vector4f> positions(inlinePositions.data(), count <= s_InlineJoints ? count : 0);
   std::span<float> lengths(inlineLengths.data(), count <= s_InlineJoints ? count - 1 : 0);
   if (count > s_InlineJoints) {
      heapPositions.resize(count);
      heapLengths.resize(count - 1);
      positions = heapPositions;
      lengths = heapLengths;
   }

   float totalLength = 0.0f;
   for (std::size_t i = 0; i < count; ++i) {
      positions[i] = chain[i].translation;
      if (i + 1 < count) {
         lengths[i] = rtm::vector_distance3(chain[i].translation, chain[i + 1].translation);
         totalLength += lengths[i];
      }
   }
   // Where a solve leaves two joints on top of each other, the bone keeps the direction it had.
   const auto boneDirection = [&](const std::size_t i) {
      return rtm::vector_normalize3(rtm::vector_sub(chain[i + 1].translation, chain[i].translation), rtm::vector_set(0.0f, 1.0f, 0.0f));
   };

   const rtm::vector4f root = chain[0].translation;
   const rtm::vector4f target = settings.target;
   uint32_t iterations = 0;
   if (rtm::vector_distance3(root, target) >= totalLength) {
      // Out of reach: straight at it.
      for (std::size_t i = 0; i + 1 < count; ++i) {
         positions[i + 1] = PlaceOnLine(positions[i], target, lengths[i], boneDirection(i));
      }
   } else {
      // Every step below moves joints along lines through other joints, so a chain on one line with its
      // target would never leave it. It is bent first, unless its longest bone is longer than the
      // others and the distance to the target together: such a chain cannot reach, and comes nearest
      // folded flat along the line.
      const bool isMoving = settings.maxIterations > 0 && rtm::vector_distance3(positions[count - 1], target) > settings.tolerance;
      const float longest = *std::ranges::max_element(lengths);
      if (isMoving && 2.0f * longest - totalLength < rtm::vector_distance3(root, target)) {
         const rtm::vector4f direction = FindBendDirection(positions, chain[0].rotation, target, totalLength);
         if (rtm::vector_length_squared3(direction) > 0.0f) {
            Arch(positions, lengths, target, totalLength, direction);
         }
      }
      while (iterations < settings.maxIterations && rtm::vector_distance3(positions[count - 1], target) > settings.tolerance) {
         ++iterations;
         positions[count - 1] = target;
         for (std::size_t i = count - 1; i-- > 0;) {
            positions[i] = PlaceOnLine(positions[i + 1], positions[i], lengths[i], rtm::vector_neg(boneDirection(i)));
         }
         positions[0] = root;
         for (std::size_t i = 0; i + 1 < count; ++i) {
            positions[i + 1] = PlaceOnLine(positions[i], positions[i + 1], lengths[i], boneDirection(i));
         }
      }
   }

   // From positions to rotations (see Fabrik.h), root first. A bone of no length has no direction
   // to turn.
   for (std::size_t i = 0; i + 1 < count; ++i) {
      if (lengths[i] > 0.0f) {
         RotateChain(chain, i, ShortestArc(rtm::vector_sub(chain[i + 1].translation, chain[i].translation), rtm::vector_sub(positions[i + 1], chain[i].translation)));
      }
   }

   const float error = rtm::vector_distance3(chain[count - 1].translation, target);
   return {.isReached = error <= settings.tolerance, .error = error, .iterations = iterations};
}

}
