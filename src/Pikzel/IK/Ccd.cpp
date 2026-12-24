#include "Pikzel/IK/Ccd.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/IK/IKMath.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace Pikzel {

namespace {

constexpr std::size_t s_InlineJoints = 32;


// rotation, limited to at most maxAngle about its own axis.
rtm::quatf
LimitAngle(const rtm::quatf& rotation, const float maxAngle) {
   const float angle = rtm::quat_get_angle(rotation);
   if (angle <= maxAngle) {
      return rotation;
   }
   return rtm::quat_from_axis_angle(rtm::quat_get_axis(rotation), maxAngle);
}

}


IKResult
SolveCcd(const std::span<rtm::vqvf> chain, const CcdSettings& settings, const IKChainLimits& limits) {
   PKZL_CORE_ASSERT(chain.size() >= 2, "CCD needs a chain of at least two joints");
   const std::size_t count = chain.size();
   const std::size_t end = count - 1;

   // The chain as it was, for working out the joints' parents as the solve turns them (see
   // IKChainLimits). Only needed with limits.
   std::array<rtm::vqvf, s_InlineJoints> inlineStart;
   std::vector<rtm::vqvf> heapStart;
   std::span<const rtm::vqvf> start;
   if (!limits.joints.empty()) {
      if (count <= s_InlineJoints) {
         std::ranges::copy(chain, inlineStart.begin());
         start = std::span(inlineStart.data(), count);
      } else {
         heapStart.assign(chain.begin(), chain.end());
         start = heapStart;
      }
   }

   const rtm::vector4f target = settings.target;
   uint32_t iterations = 0;
   float error = rtm::vector_distance3(chain[end].translation, target);
   while (iterations < settings.maxIterations && error > settings.tolerance) {
      ++iterations;
      for (std::size_t i = end; i-- > 0;) {
         const rtm::vector4f pivot = chain[i].translation;
         const rtm::quatf turn = ShortestArc(rtm::vector_sub(chain[end].translation, pivot), rtm::vector_sub(target, pivot));
         RotateChain(chain, i, LimitAngle(turn, settings.maxStepAngle));
         ClampChainJoint(chain, start, limits, i);
      }
      error = rtm::vector_distance3(chain[end].translation, target);
   }
   return {.isReached = error <= settings.tolerance, .error = error, .iterations = iterations};
}

}
