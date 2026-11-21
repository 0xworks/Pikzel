#include "Pikzel/Physics/RagdollDefinition.h"

#include <cmath>
#include <format>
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
         break;
      case RagdollJointType::Hinge:
         CheckRange(constraint.lowerAngle, constraint.upperAngle, MaxRagdollJointAngle, joint, "hinge angle");
         break;
      default:
         throw std::invalid_argument(std::format("bone '{}' has a constraint type that does not exist", joint));
   }
}

}


void
CheckRagdollDefinition(const RagdollDefinition& definition) {
   if (!(definition.jointFriction >= 0.0f) || !std::isfinite(definition.jointFriction)) {
      throw std::invalid_argument(std::format("the joint friction is {}, which must not be negative", definition.jointFriction));
   }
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
      }
      CheckShape(bone.shape, bone.joint);
      declared.insert(bone.joint);
   }
}

}
