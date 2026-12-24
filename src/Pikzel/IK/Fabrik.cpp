#include "Pikzel/IK/Fabrik.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/IK/IKMath.h"

#include <rtm/vector4f.h>

#include <array>
#include <vector>

namespace Pikzel {

namespace {

// Chains up to this long keep their positions and lengths on the stack.
constexpr std::size_t s_InlineJoints = 32;


// The joint at its bone's length from anchor, on the line from anchor towards towards. If the two
// coincide, the line is taken from fallback instead (a direction).
rtm::vector4f
PlaceOnLine(const rtm::vector4f& anchor, const rtm::vector4f& towards, const float length, const rtm::vector4f& fallback) {
   const rtm::vector4f direction = rtm::vector_normalize3(rtm::vector_sub(towards, anchor), fallback);
   return rtm::vector_add(anchor, rtm::vector_mul(direction, length));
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

   const rtm::vector4f root = positions[0];
   const rtm::vector4f target = settings.target;
   uint32_t iterations = 0;
   if (rtm::vector_distance3(root, target) >= totalLength) {
      // Out of reach: straight at it.
      for (std::size_t i = 0; i + 1 < count; ++i) {
         positions[i + 1] = PlaceOnLine(positions[i], target, lengths[i], boneDirection(i));
      }
   } else {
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
