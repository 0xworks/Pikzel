#include "Pikzel/IK/Dls.h"
#include "Pikzel/Core/Assert.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory_resource>
#include <vector>

namespace Pikzel {

namespace {

// The axis and angle of rotation as one vector (the axis times the angle), the short way round.
rtm::vector4f
ToRotationVector(const rtm::quatf& rotation) {
   const rtm::quatf shortWay = rtm::quat_get_w(rotation) < 0.0f ? rtm::quat_neg(rotation) : rotation;
   const rtm::vector4f vector = rtm::quat_to_vector(shortWay);
   const float sine = rtm::vector_length3(vector);
   if (sine < 1e-7f) {
      // A small angle's sine is the angle: 2 sin(θ/2) ≈ θ.
      return rtm::vector_mul(vector, 2.0f);
   }
   const float angle = 2.0f * std::atan2(sine, rtm::quat_get_w(shortWay));
   return rtm::vector_mul(vector, angle / sine);
}


// The rotation from where the joint is turned to where the constraint wants it, applied after it
// (about model space's axes, as RotateChain turns joints): rotation = quat_mul(now, delta).
rtm::vector4f
RotationError(const rtm::quatf& now, const rtm::quatf& target) {
   return ToRotationVector(rtm::quat_mul(rtm::quat_conjugate(now), target));
}


// Solves A x = b in place for symmetric positive definite A (n × n, row major), by Cholesky
// factorisation A = L Lᵀ, then forward and back substitution. A is overwritten by L, b by x.
void
SolveCholesky(std::span<float> a, std::span<float> b, const std::size_t n) {
   for (std::size_t j = 0; j < n; ++j) {
      float diagonal = a[j * n + j];
      for (std::size_t k = 0; k < j; ++k) {
         diagonal -= a[j * n + k] * a[j * n + k];
      }
      // Damping keeps A positive definite; the floor only guards against rounding.
      diagonal = std::sqrt(std::max(diagonal, 1e-12f));
      a[j * n + j] = diagonal;
      for (std::size_t i = j + 1; i < n; ++i) {
         float value = a[i * n + j];
         for (std::size_t k = 0; k < j; ++k) {
            value -= a[i * n + k] * a[j * n + k];
         }
         a[i * n + j] = value / diagonal;
      }
   }
   // L y = b.
   for (std::size_t i = 0; i < n; ++i) {
      float value = b[i];
      for (std::size_t k = 0; k < i; ++k) {
         value -= a[i * n + k] * b[k];
      }
      b[i] = value / a[i * n + i];
   }
   // Lᵀ x = y.
   for (std::size_t i = n; i-- > 0;) {
      float value = b[i];
      for (std::size_t k = i + 1; k < n; ++k) {
         value -= a[k * n + i] * b[k];
      }
      b[i] = value / a[i * n + i];
   }
}

}


IKResult
SolveDls(const std::span<rtm::vqvf> chain, const std::span<const IKConstraint> constraints, const DlsSettings& settings, const IKChainLimits& limits) {
   PKZL_CORE_ASSERT(chain.size() >= 2, "Damped least squares needs a chain of at least two joints");
   const std::size_t count = chain.size();

   float length = 0.0f;
   for (std::size_t i = 0; i + 1 < count; ++i) {
      length += rtm::vector_distance3(chain[i].translation, chain[i + 1].translation);
   }
   length = length > 0.0f ? length : 1.0f;
   const float lambda = settings.damping * length;

   // Only the joints down to the lowest constrained one can help; the rest are left alone.
   std::size_t rowCount = 0;
   std::size_t lowest = 0;
   for (const IKConstraint& constraint : constraints) {
      PKZL_CORE_ASSERT(constraint.joint < count, "A constraint on a joint that is not in the chain");
      rowCount += (constraint.position ? 3 : 0) + (constraint.rotation ? 3 : 0);
      lowest = std::max(lowest, constraint.joint);
   }
   const std::size_t columnCount = 3 * (lowest + 1);
   if (rowCount == 0) {
      return {.isReached = true};
   }

   // The matrices live in a buffer on the stack, which a monotonic resource hands out without
   // freeing, falling back to the heap only for a solve too large for it.
   std::array<std::byte, 16384> buffer;
   std::pmr::monotonic_buffer_resource arena(buffer.data(), buffer.size());
   std::pmr::vector<float> jacobian(rowCount * columnCount, &arena);
   std::pmr::vector<float> system(rowCount * rowCount, &arena);
   std::pmr::vector<float> error(rowCount, &arena);
   std::pmr::vector<float> step(columnCount, &arena);
   std::pmr::vector<rtm::vqvf> start(&arena);
   if (!limits.joints.empty()) {
      start.assign(chain.begin(), chain.end());
   }

   const std::array<rtm::vector4f, 3> axes = {rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 0.0f, 1.0f)};
   // The largest goal's error, as tolerance measures it.
   const auto measure = [&] {
      float largest = 0.0f;
      for (const IKConstraint& constraint : constraints) {
         if (constraint.position) {
            largest = std::max(largest, static_cast<float>(rtm::vector_distance3(chain[constraint.joint].translation, *constraint.position)));
         }
         if (constraint.rotation) {
            largest = std::max(largest, rtm::vector_length3(RotationError(chain[constraint.joint].rotation, *constraint.rotation)) * length);
         }
      }
      return largest;
   };

   uint32_t iterations = 0;
   float largestError = measure();
   while (iterations < settings.maxIterations && largestError > settings.tolerance) {
      ++iterations;

      // J and e, a goal's rows scaled by the square root of its weight.
      std::ranges::fill(jacobian, 0.0f);
      std::size_t row = 0;
      for (const IKConstraint& constraint : constraints) {
         const rtm::vector4f point = chain[constraint.joint].translation;
         if (constraint.position) {
            const float scale = std::sqrt(std::max(constraint.positionWeight, 0.0f));
            const rtm::vector4f difference = rtm::vector_mul(rtm::vector_sub(*constraint.position, point), scale);
            for (std::size_t joint = 0; joint < constraint.joint; ++joint) {
               const rtm::vector4f arm = rtm::vector_sub(point, chain[joint].translation);
               for (std::size_t axis = 0; axis < 3; ++axis) {
                  const rtm::vector4f moved = rtm::vector_mul(rtm::vector_cross3(axes[axis], arm), scale);
                  const std::size_t column = 3 * joint + axis;
                  jacobian[(row + 0) * columnCount + column] = rtm::vector_get_x(moved);
                  jacobian[(row + 1) * columnCount + column] = rtm::vector_get_y(moved);
                  jacobian[(row + 2) * columnCount + column] = rtm::vector_get_z(moved);
               }
            }
            error[row + 0] = rtm::vector_get_x(difference);
            error[row + 1] = rtm::vector_get_y(difference);
            error[row + 2] = rtm::vector_get_z(difference);
            row += 3;
         }
         if (constraint.rotation) {
            // Rotation rows in units of distance: angles times the chain's length.
            const float scale = std::sqrt(std::max(constraint.rotationWeight, 0.0f)) * length;
            const rtm::vector4f difference = rtm::vector_mul(RotationError(chain[constraint.joint].rotation, *constraint.rotation), scale);
            for (std::size_t joint = 0; joint <= constraint.joint; ++joint) {
               for (std::size_t axis = 0; axis < 3; ++axis) {
                  jacobian[(row + axis) * columnCount + 3 * joint + axis] = scale;
               }
            }
            error[row + 0] = rtm::vector_get_x(difference);
            error[row + 1] = rtm::vector_get_y(difference);
            error[row + 2] = rtm::vector_get_z(difference);
            row += 3;
         }
      }

      // (J Jᵀ + λ² I) y = e, then Δθ = Jᵀ y.
      for (std::size_t i = 0; i < rowCount; ++i) {
         for (std::size_t j = 0; j <= i; ++j) {
            float dot = 0.0f;
            for (std::size_t k = 0; k < columnCount; ++k) {
               dot += jacobian[i * columnCount + k] * jacobian[j * columnCount + k];
            }
            system[i * rowCount + j] = dot;
            system[j * rowCount + i] = dot;
         }
         system[i * rowCount + i] += lambda * lambda;
      }
      SolveCholesky(system, error, rowCount);
      for (std::size_t k = 0; k < columnCount; ++k) {
         float value = 0.0f;
         for (std::size_t i = 0; i < rowCount; ++i) {
            value += jacobian[i * columnCount + k] * error[i];
         }
         step[k] = value;
      }

      // Apply the step from the lowest joint up (see Dls.h), then clamp to the limits.
      for (std::size_t joint = lowest + 1; joint-- > 0;) {
         const rtm::vector4f turn = rtm::vector_set(step[3 * joint], step[3 * joint + 1], step[3 * joint + 2]);
         const float angle = rtm::vector_length3(turn);
         if (angle > 1e-9f) {
            RotateChain(chain, joint, rtm::quat_from_axis_angle(rtm::vector_div(turn, rtm::vector_set(angle)), std::min(angle, settings.maxStepAngle)));
         }
      }
      for (std::size_t joint = 0; joint <= lowest; ++joint) {
         ClampChainJoint(chain, start, limits, joint);
      }
      largestError = measure();
   }
   return {.isReached = largestError <= settings.tolerance, .error = largestError, .iterations = iterations};
}

}
