#include "Pikzel/Physics/RagdollDefinition.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace Pikzel {

namespace {

// Loose enough for numbers that went through a text file and back, tight enough to catch an
// axis that was never normalised.
constexpr float s_UnitLengthTolerance = 1e-4f;


bool
IsUnitLength(const std::span<const float> vector) {
   float lengthSquared = 0.0f;
   for (const float component : vector) {
      lengthSquared += component * component;
   }
   return std::abs(lengthSquared - 1.0f) <= 2.0f * s_UnitLengthTolerance;
}


// Written as !(x > 0), not x <= 0, so that NaN is rejected too.
void
CheckPositive(const float value, const std::string_view joint, const std::string_view what) {
   if (!(value > 0.0f) || !std::isfinite(value)) {
      throw std::invalid_argument(std::format("bone '{}' has a {} of {}, which must be positive", joint, what, value));
   }
}


void
CheckRange(const float lower, const float upper, const float limit, const std::string_view joint, const std::string_view what) {
   if (!(lower >= -limit && upper <= limit && lower <= upper)) {
      throw std::invalid_argument(std::format("bone '{}' has a {} range of {} to {}, which must be in order and within +/-{:.4} radians", joint, what, lower, upper, limit));
   }
}


void
CheckShape(const RagdollShape& shape, const std::string_view joint) {
   for (const float coordinate : shape.center) {
      if (!std::isfinite(coordinate)) {
         throw std::invalid_argument(std::format("bone '{}' has a shape center that is not a finite position", joint));
      }
   }
   CheckPositive(shape.density, joint, "density");
   switch (shape.type) {
      case RagdollShapeType::Capsule:
         if (!IsUnitLength(shape.axis)) {
            throw std::invalid_argument(std::format("bone '{}' has a capsule axis that is not a unit vector", joint));
         }
         CheckPositive(shape.radius, joint, "radius");
         CheckPositive(shape.halfLength, joint, "half length");
         break;
      case RagdollShapeType::Sphere:
         CheckPositive(shape.radius, joint, "radius");
         break;
      case RagdollShapeType::Box:
         if (!IsUnitLength(shape.rotation)) {
            throw std::invalid_argument(std::format("bone '{}' has a box rotation that is not a unit quaternion", joint));
         }
         for (const float halfExtent : shape.halfExtents) {
            CheckPositive(halfExtent, joint, "box half extent");
         }
         break;
      default:
         throw std::invalid_argument(std::format("bone '{}' has a shape type that does not exist", joint));
   }
}


void
CheckJoint(const RagdollJoint& constraint, const std::string_view joint) {
   if (!IsUnitLength(constraint.axis)) {
      throw std::invalid_argument(std::format("bone '{}' has a constraint axis that is not a unit vector", joint));
   }
   switch (constraint.type) {
      case RagdollJointType::Ball:
         if (!(constraint.coneAngle >= 0.0f && constraint.coneAngle <= MaxRagdollConeAngle)) {
            throw std::invalid_argument(std::format("bone '{}' has a cone angle of {}, which must be from 0 to {:.4} radians", joint, constraint.coneAngle, MaxRagdollConeAngle));
         }
         CheckRange(constraint.lowerTwistAngle, constraint.upperTwistAngle, MaxRagdollJointAngle, joint, "twist");
         if (constraint.coneAxis) {
            const std::array<float, 3>& center = *constraint.coneAxis;
            if (!IsUnitLength(center)) {
               throw std::invalid_argument(std::format("bone '{}' has a cone axis that is not a unit vector", joint));
            }
            // The bind pose's swing is the angle between the axis and the cone's center.
            const float dot = constraint.axis[0] * center[0] + constraint.axis[1] * center[1] + constraint.axis[2] * center[2];
            const float swing = std::acos(std::clamp(dot, -1.0f, 1.0f));
            if (swing > constraint.coneAngle + s_UnitLengthTolerance) {
               throw std::invalid_argument(std::format("bone '{}' has its axis {:.4} radians from its cone axis, outside its cone of {:.4} radians, so its bind pose is beyond its limit", joint, swing, constraint.coneAngle));
            }
         }
         break;
      case RagdollJointType::Hinge:
         CheckRange(constraint.lowerAngle, constraint.upperAngle, MaxRagdollJointAngle, joint, "hinge angle");
         break;
      default:
         throw std::invalid_argument(std::format("bone '{}' has a constraint type that does not exist", joint));
   }
}

}


float
GetVolume(const RagdollShape& shape) {
   constexpr float pi = std::numbers::pi_v<float>;
   const float sphere = 4.0f / 3.0f * pi * shape.radius * shape.radius * shape.radius;
   switch (shape.type) {
      case RagdollShapeType::Capsule:
         return sphere + pi * shape.radius * shape.radius * 2.0f * shape.halfLength;
      case RagdollShapeType::Sphere:
         return sphere;
      case RagdollShapeType::Box:
         return 8.0f * shape.halfExtents[0] * shape.halfExtents[1] * shape.halfExtents[2];
   }
   return 0.0f;
}


void
CheckRagdollDefinition(const RagdollDefinition& definition) {
   const auto checkNotNegative = [](const float value, const std::string_view what) {
      if (!(value >= 0.0f) || !std::isfinite(value)) {
         throw std::invalid_argument(std::format("the {} is {}, which must not be negative", what, value));
      }
   };
   checkNotNegative(definition.jointFriction, "joint friction");
   checkNotNegative(definition.relaxedHertz, "relaxed spring's frequency");
   checkNotNegative(definition.relaxedDampingRatio, "relaxed spring's damping ratio");
   checkNotNegative(definition.limitFriction, "limit friction");
   checkNotNegative(definition.softLimitAngle, "soft limit angle");
   checkNotNegative(definition.muscleHertz, "muscles' spring's frequency");
   checkNotNegative(definition.muscleDampingRatio, "muscles' spring's damping ratio");
   // The joints of the bones checked so far: a parent must be among them.
   std::unordered_set<std::string_view> declared;
   for (const RagdollBone& bone : definition.bones) {
      if (bone.joint.empty()) {
         throw std::invalid_argument("a bone has no joint");
      }
      if (declared.contains(bone.joint)) {
         throw std::invalid_argument(std::format("there are two bones for joint '{}'", bone.joint));
      }
      if (bone.parent.empty()) {
         if (!declared.empty()) {
            throw std::invalid_argument(std::format("bone '{}' has no parent, but only the first bone, the root, may have none", bone.joint));
         }
      } else {
         // Parents come first, so a parent declared later, or a bone that is its own parent, is
         // rejected here: that is what rules out cycles.
         if (!declared.contains(bone.parent)) {
            throw std::invalid_argument(std::format("bone '{}' has parent '{}', which is not a bone declared before it", bone.joint, bone.parent));
         }
         CheckJoint(bone.constraint, bone.joint);
         if (!IsUnitLength(bone.relaxedRotation)) {
            throw std::invalid_argument(std::format("bone '{}' has a relaxed rotation that is not a unit quaternion", bone.joint));
         }
         if (!(bone.muscleStrength >= 0.0f) || !std::isfinite(bone.muscleStrength)) {
            throw std::invalid_argument(std::format("bone '{}' has a muscle strength of {}, which must not be negative", bone.joint, bone.muscleStrength));
         }
      }
      CheckShape(bone.shape, bone.joint);
      declared.insert(bone.joint);
   }
}

}
