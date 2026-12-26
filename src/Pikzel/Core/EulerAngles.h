#pragma once

#include <rtm/types.h>

#include <array>
#include <optional>

// Rotations as three angles, which people can reason about, where the engine stores quaternions.
//
// The convention: rotate about X first, then Y, then Z, each about the fixed world axes. Going from
// angles to a quaternion loses which of several sets of angles it was made from: X = 0, Y = 100, Z = 0
// is the same rotation as X = 180, Y = 80, Z = 180, and either is the same with whole turns added.
// The set matters to whoever edits one of the angles, since setting Y to 110 in those two gives
// different rotations. So going back takes angles to stay close to, and whatever edits angles
// remembers them while they are edited (see RotationEditor in PikzelImGui/FieldWidgets.h).
//
// The alternative is to store the angles in Transform, beside the quaternion. That would keep what
// was typed for good, but every write to a rotation, by physics, animation and scripts too, would have
// to keep the two in step, for something only an editor needs.
namespace Pikzel {

rtm::quatf FromEulerDegrees(const std::array<float, 3>& degrees);

// The angles that give rotation and are closest to reference: the angles it had before, if it has
// turned a little, or zero for the simplest. With Y at 90 or -90 (gimbal lock), X and Z turn about the
// same axis, so X is taken from reference and Z makes up the rest.
std::array<float, 3> ToEulerDegrees(const rtm::quatf& rotation, const std::array<float, 3>& reference = {});

// An edit to some of a rotation's angles, for making the same edit to other rotations: the two
// quaternions alone do not say which of the angles was edited.
struct EulerAngleEdit {
   // The rotation the edit made (x, y, z, w).
   std::array<float, 4> rotation = {0.0f, 0.0f, 0.0f, 1.0f};
   // The angles before the edit. Another rotation's angles are taken from the set closest to them, so
   // that rotations that were the same still are after the edit.
   std::array<float, 3> before = {};
   // What each angle, X, Y and Z, was set to, for those that were changed.
   std::array<std::optional<float>, 3> degrees;
};

}
