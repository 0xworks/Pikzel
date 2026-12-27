#include "PikzelEd/TransformGizmo.h"
#include "Pikzel/IK/IKMath.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/Components/JiggleBones.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>
#include <ImGuizmo.h>

#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <utility>

namespace Pikzel {

namespace {

// Scales closer to zero than this are left alone when separating rotation from scale.
constexpr float s_MinScale = 1e-6f;

// A collider's frame is never scaled smaller than this, in metres, so that a collider of radius
// 0 still has a matrix ImGuizmo can invert.
constexpr float s_MinColliderScale = 1e-4f;

// How far a collider frame's axis may differ in length from what it was given, in metres, and
// still count as unchanged: ImGuizmo's scaling rebuilds every axis, the ones not dragged included,
// with rounding errors that should not creep into the radius or length.
constexpr float s_ColliderScaleTolerance = 1e-5f;


// ImGuizmo takes matrices as 16 floats, row after row. With RTM's row-vector convention,
// rows are the matrix's axes, followed by the translation: the same layout ImGuizmo expects.
using FloatMatrix = std::array<float, 16>;


FloatMatrix
ToFloats(const rtm::matrix4x4f& matrix) {
   FloatMatrix floats{};
   rtm::vector_store(matrix.x_axis, &floats[0]);
   rtm::vector_store(matrix.y_axis, &floats[4]);
   rtm::vector_store(matrix.z_axis, &floats[8]);
   rtm::vector_store(matrix.w_axis, &floats[12]);
   return floats;
}


// A 3x4 matrix leaves the fourth column implicit: 0 for the axes, 1 for the translation.
FloatMatrix
ToFloats(const rtm::matrix3x4f& matrix) {
   FloatMatrix floats = ToFloats(rtm::matrix4x4f{matrix.x_axis, matrix.y_axis, matrix.z_axis, matrix.w_axis});
   floats[3] = 0.0f;
   floats[7] = 0.0f;
   floats[11] = 0.0f;
   floats[15] = 1.0f;
   return floats;
}


// ImGuizmo draws no gizmo whose clip space z is below 0.001, which it takes to be behind the camera. With
// the engine's projection that z is the near distance, wherever the gizmo is (see
// CreatePerspectiveMatrix), so close to something small, where the near distance is tiny, there would be
// none. The z decides nothing about where the gizmo is drawn, so it is given one that is large enough.
FloatMatrix
ToGizmoProjection(const rtm::matrix4x4f& projection) {
   FloatMatrix floats = ToFloats(projection);
   floats[14] = std::max(floats[14], 0.01f);
   return floats;
}


rtm::matrix3x4f
ToAffineMatrix(const FloatMatrix& floats) {
   return rtm::matrix_set(rtm::vector_load(&floats[0]), rtm::vector_load(&floats[4]), rtm::vector_load(&floats[8]), rtm::vector_load(&floats[12]));
}


ImGuizmo::OPERATION
ToImGuizmo(const TransformGizmo::Operation operation) {
   switch (operation) {
      case TransformGizmo::Operation::Translate:
         return ImGuizmo::TRANSLATE;
      case TransformGizmo::Operation::Rotate:
         return ImGuizmo::ROTATE;
      case TransformGizmo::Operation::Scale:
         return ImGuizmo::SCALE;
   }
   return ImGuizmo::TRANSLATE;
}


// Writes the part of transform that operation changes, taken from matrix, which is transform's
// matrix as ImGuizmo changed it. Both are in the same space (the world, here).
void
ApplyToTransform(const TransformGizmo::Operation operation, const rtm::matrix3x4f& matrix, Transform& transform) {
   const std::array<rtm::vector4f, 3> axes = {matrix.x_axis, matrix.y_axis, matrix.z_axis};
   const std::array<float, 3> oldScale = {rtm::vector_get_x(transform.Scale), rtm::vector_get_y(transform.Scale), rtm::vector_get_z(transform.Scale)};

   switch (operation) {
      case TransformGizmo::Operation::Translate:
         transform.Translation = rtm::vector_set(rtm::vector_get_x(matrix.w_axis), rtm::vector_get_y(matrix.w_axis), rtm::vector_get_z(matrix.w_axis), 0.0f);
         break;

      case TransformGizmo::Operation::Rotate: {
         // Each axis is its scale times the rotated unit axis. Dividing by the scale the entity
         // already has, sign included, leaves just the rotation, so a mirrored entity keeps its
         // mirror on the axis it had it on. TransformFromMatrix then takes the rotation from
         // what is left, which is already a rotation up to rounding: the matrix ImGuizmo was
         // given had perpendicular axes, and turning it keeps them perpendicular.
         std::array<rtm::vector4f, 3> unscaled = axes;
         for (size_t axis = 0; axis < 3; ++axis) {
            if (rtm::scalar_abs(oldScale[axis]) > s_MinScale) {
               unscaled[axis] = rtm::vector_mul(axes[axis], 1.0f / oldScale[axis]);
            }
         }
         transform.Rotation = TransformFromMatrix(rtm::matrix_set(unscaled[0], unscaled[1], unscaled[2], rtm::vector_zero())).Rotation;
         break;
      }

      case TransformGizmo::Operation::Scale: {
         // ImGuizmo scales along the entity's own axes, so each axis's new length is its new
         // scale. Lengths have no sign: the old scale's sign is kept, so a mirror survives.
         std::array<float, 3> scale{};
         for (size_t axis = 0; axis < 3; ++axis) {
            const float length = rtm::vector_length3(axes[axis]);
            scale[axis] = oldScale[axis] < 0.0f ? -length : length;
         }
         transform.Scale = rtm::vector_set(scale[0], scale[1], scale[2], 0.0f);
         break;
      }
   }
}

}


TransformGizmo::TransformGizmo() {
   // By default ImGuizmo flips an axis that points away from the camera so its handle stays easy
   // to grab, marking the flipped arrow with dark hatching. The editor always shows the positive
   // axes instead, so an arrow's direction can be read at a glance, as in most DCC tools. The
   // setting lives in ImGuizmo's global context and persists, so it is set once here.
   ImGuizmo::AllowAxisFlip(false);
}


void
TransformGizmo::BeginFrame() {
   ImGuizmo::BeginFrame();

   // Starting from ImGuizmo's defaults each frame keeps the sizes in step with the display
   // scale, which can change when the window moves to another monitor. ImGuizmo's sizes are in
   // pixels, so they are scaled like any other size the editor gives ImGui (see
   // LogicalPixels.h).
   ImGuizmo::Style& style = ImGuizmo::GetStyle();
   style = ImGuizmo::Style();
   const float scale = GetUiScale();
   style.TranslationLineThickness *= scale;
   style.TranslationLineArrowSize *= scale;
   style.RotationLineThickness *= scale;
   style.RotationOuterLineThickness *= scale;
   style.ScaleLineThickness *= scale;
   style.ScaleLineCircleSize *= scale;
   style.HatchedAxisLineThickness *= scale;
   style.CenterCircleSize *= scale;

   // The axes in the colours the properties panel uses for X, Y and Z.
   style.Colors[ImGuizmo::DIRECTION_X] = Theme::AxisX;
   style.Colors[ImGuizmo::DIRECTION_Y] = Theme::AxisY;
   style.Colors[ImGuizmo::DIRECTION_Z] = Theme::AxisZ;
   style.Colors[ImGuizmo::PLANE_X] = Theme::WithAlpha(Theme::AxisX, 0.38f);
   style.Colors[ImGuizmo::PLANE_Y] = Theme::WithAlpha(Theme::AxisY, 0.38f);
   style.Colors[ImGuizmo::PLANE_Z] = Theme::WithAlpha(Theme::AxisZ, 0.38f);
}


bool
TransformGizmo::Draw(Scene& scene, const Entity active, const std::span<const Entity> entities, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, const ImVec2 position, const ImVec2 size, const bool isEnabled) {
   // A group's handles are where the drag has taken them, rather than where active is, which can
   // differ when active is carried along by a scaled ancestor.
   const bool isGroup = entities.size() != 1 || entities.front() != active;
   if (isGroup && !IsUsing()) {
      m_Group.Begin(scene, entities, active);
      m_GroupPivot = m_Group.GetPivotStart();
   }
   Transform world = isGroup ? m_GroupPivot : scene.ComputeWorldTransform(active);

   const FloatMatrix viewFloats = ToFloats(view);
   const FloatMatrix projectionFloats = ToGizmoProjection(projection);
   FloatMatrix worldFloats = ToFloats(MatrixFromTransform(world));

   std::array<float, 3> snap{};
   switch (m_Operation) {
      case Operation::Translate:
         snap.fill(m_TranslationStep);
         break;
      case Operation::Rotate:
         // ImGuizmo takes the rotation step in degrees, in the first element.
         snap.fill(m_RotationStepDegrees);
         break;
      case Operation::Scale:
         snap.fill(m_ScaleStep);
         break;
   }

   const ImGuizmo::MODE mode = m_Space == Space::Local || m_Operation == Operation::Scale ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

   ImGuizmo::SetOrthographic(false);
   ImGuizmo::SetDrawlist();
   ImGuizmo::SetRect(position.x, position.y, size.x, size.y);
   ImGuizmo::Enable(isEnabled);
   ImGuizmo::PushID(this);
   const bool isChanged = ImGuizmo::Manipulate(viewFloats.data(), projectionFloats.data(), ToImGuizmo(m_Operation), mode, worldFloats.data(), nullptr, m_IsSnapping ? snap.data() : nullptr);
   ImGuizmo::PopID();
   if (!isChanged) {
      return false;
   }

   if (isGroup) {
      ApplyToTransform(m_Operation, ToAffineMatrix(worldFloats), m_GroupPivot);
      m_Group.Apply(scene, m_GroupPivot);
      return true;
   }

   // The change is applied to the world transform, which is then expressed relative to the
   // parent. Only the part the operation changes is copied into the entity's Transform: the
   // others come back from RelativeTransform equal up to rounding, and writing them would
   // nudge them a little on every frame of a drag.
   ApplyToTransform(m_Operation, ToAffineMatrix(worldFloats), world);
   Transform& local = scene.Get<Transform>(active);
   const Transform newLocal = RelativeTransform(world, scene.ComputeParentWorldTransform(active), local);
   switch (m_Operation) {
      case Operation::Translate:
         local.Translation = newLocal.Translation;
         break;
      case Operation::Rotate:
         local.Rotation = newLocal.Rotation;
         break;
      case Operation::Scale:
         local.Scale = newLocal.Scale;
         break;
   }
   return true;
}


bool
TransformGizmo::DrawCollider(JiggleBonesCollider& collider, const Transform& joint, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, const ImVec2 position, const ImVec2 size, const bool isEnabled) {
   const rtm::vector4f start = rtm::vector_load3(collider.Start.data());
   const rtm::vector4f end = rtm::vector_load3(collider.End.data());
   const float halfLength = 0.5f * rtm::vector_distance3(start, end);
   Capsule capsule = {
      .middle = rtm::vector_mul(rtm::vector_add(start, end), 0.5f),
      .direction = halfLength > s_MinColliderScale ? rtm::vector_normalize3(rtm::vector_sub(end, start)) : rtm::vector_set(0.0f, 1.0f, 0.0f, 0.0f),
      .halfLength = halfLength,
      .radius = collider.Radius,
   };
   if (!ManipulateCapsule(capsule, false, MatrixFromTransform(joint), view, projection, position, size, isEnabled)) {
      return false;
   }
   const rtm::vector4f halfAxis = rtm::vector_mul(capsule.direction, capsule.halfLength);
   rtm::vector_store3(rtm::vector_sub(capsule.middle, halfAxis), collider.Start.data());
   rtm::vector_store3(rtm::vector_add(capsule.middle, halfAxis), collider.End.data());
   collider.Radius = capsule.radius;
   return true;
}


bool
TransformGizmo::DrawRagdollShape(RagdollShape& shape, const Transform& joint, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, const ImVec2 position, const ImVec2 size, const bool isEnabled) {
   const rtm::matrix3x4f jointMatrix = MatrixFromTransform(joint);
   const rtm::vector4f center = rtm::vector_load3(shape.center.data());
   switch (shape.type) {
      case RagdollShapeType::Capsule:
      case RagdollShapeType::Sphere: {
         // A sphere is a capsule of no length, whose handles all set its radius.
         const bool isSphere = shape.type == RagdollShapeType::Sphere;
         Capsule capsule = {
            .middle = center,
            .direction = isSphere ? rtm::vector_set(0.0f, 1.0f, 0.0f, 0.0f) : rtm::vector_normalize3(rtm::vector_load3(shape.axis.data())),
            .halfLength = isSphere ? 0.0f : shape.halfLength,
            .radius = shape.radius,
         };
         if (!ManipulateCapsule(capsule, isSphere, jointMatrix, view, projection, position, size, isEnabled)) {
            return false;
         }
         rtm::vector_store3(capsule.middle, shape.center.data());
         shape.radius = capsule.radius;
         if (!isSphere) {
            rtm::vector_store3(capsule.direction, shape.axis.data());
            shape.halfLength = capsule.halfLength;
         }
         return true;
      }

      case RagdollShapeType::Box: {
         // The box's own frame: its rotation, with each axis as long as half the box's size
         // along it, so that scaling an axis scales that half extent.
         const rtm::quatf rotation = rtm::quat_normalize(rtm::quat_load(shape.rotation.data()));
         const std::array<float, 3> halfExtents = {std::max(shape.halfExtents[0], s_MinColliderScale), std::max(shape.halfExtents[1], s_MinColliderScale), std::max(shape.halfExtents[2], s_MinColliderScale)};
         const rtm::matrix3x4f frame = rtm::matrix_set(rtm::vector_mul(rtm::quat_mul_vector3(rtm::vector_set(1.0f, 0.0f, 0.0f, 0.0f), rotation), halfExtents[0]), rtm::vector_mul(rtm::quat_mul_vector3(rtm::vector_set(0.0f, 1.0f, 0.0f, 0.0f), rotation), halfExtents[1]), rtm::vector_mul(rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f, 0.0f), rotation), halfExtents[2]), rtm::vector_set(rtm::vector_get_x(center), rtm::vector_get_y(center), rtm::vector_get_z(center), 1.0f));
         const std::optional<rtm::matrix3x4f> newFrame = ManipulateFrame(frame, jointMatrix, m_ColliderTranslationStep, view, projection, position, size, isEnabled);
         if (!newFrame) {
            return false;
         }
         const std::array<rtm::vector4f, 3> axes = {newFrame->x_axis, newFrame->y_axis, newFrame->z_axis};
         switch (m_Operation) {
            case Operation::Translate:
               rtm::vector_store3(newFrame->w_axis, shape.center.data());
               break;
            case Operation::Rotate: {
               // As for an entity (see ApplyToTransform): the axes divided by their lengths
               // leave the rotation.
               std::array<rtm::vector4f, 3> unscaled{};
               for (size_t axis = 0; axis < 3; ++axis) {
                  unscaled[axis] = rtm::vector_mul(axes[axis], 1.0f / halfExtents[axis]);
               }
               rtm::quat_store(rtm::quat_normalize(TransformFromMatrix(rtm::matrix_set(unscaled[0], unscaled[1], unscaled[2], rtm::vector_zero())).Rotation), shape.rotation.data());
               break;
            }
            case Operation::Scale:
               // Each axis scales on its own, so its new length is its new half extent. The
               // axes not dragged come back at their lengths when the drag began, which are
               // their lengths now, since only one axis changes in a drag.
               for (size_t axis = 0; axis < 3; ++axis) {
                  shape.halfExtents[axis] = rtm::vector_length3(axes[axis]);
               }
               break;
         }
         return true;
      }
   }
   return false;
}


std::optional<rtm::matrix3x4f>
TransformGizmo::ManipulateFrame(const rtm::matrix3x4f& frame, const rtm::matrix3x4f& parent, const float translationStep, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, const ImVec2 position, const ImVec2 size, const bool isEnabled) {
   const FloatMatrix viewFloats = ToFloats(view);
   const FloatMatrix projectionFloats = ToGizmoProjection(projection);
   FloatMatrix worldFloats = ToFloats(rtm::matrix_mul(frame, parent));

   std::array<float, 3> snap{};
   switch (m_Operation) {
      case Operation::Translate:
         snap.fill(translationStep);
         break;
      case Operation::Rotate:
         snap.fill(m_RotationStepDegrees);
         break;
      case Operation::Scale:
         snap.fill(m_ScaleStep);
         break;
   }

   const ImGuizmo::MODE mode = m_Space == Space::Local || m_Operation == Operation::Scale ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

   ImGuizmo::SetOrthographic(false);
   ImGuizmo::SetDrawlist();
   ImGuizmo::SetRect(position.x, position.y, size.x, size.y);
   ImGuizmo::Enable(isEnabled);
   ImGuizmo::PushID(this);
   const bool isChanged = ImGuizmo::Manipulate(viewFloats.data(), projectionFloats.data(), ToImGuizmo(m_Operation), mode, worldFloats.data(), nullptr, m_IsSnapping ? snap.data() : nullptr);
   ImGuizmo::PopID();
   if (!isChanged) {
      return std::nullopt;
   }
   // Back into the parent's space.
   return rtm::matrix_mul(ToAffineMatrix(worldFloats), rtm::matrix_inverse(parent));
}


bool
TransformGizmo::ManipulateCapsule(Capsule& capsule, const bool isSphere, const rtm::matrix3x4f& parent, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, const ImVec2 position, const ImVec2 size, const bool isEnabled) {
   const float radius = std::max(capsule.radius, s_MinColliderScale);
   const float halfLength = capsule.halfLength;
   const float halfHeight = halfLength + radius;
   // ImGuizmo scales each axis from its length when the drag began, not from the matrix it is
   // given each frame, so a scale is read against the capsule as it was then.
   if (!IsUsing()) {
      m_CapsuleDragStart = {.radius = radius, .halfLength = halfLength};
   }

   const rtm::quatf turn = ShortestArc(rtm::vector_set(0.0f, 1.0f, 0.0f, 0.0f), capsule.direction);
   const rtm::vector4f middle = capsule.middle;
   const rtm::matrix3x4f frame = rtm::matrix_set(rtm::vector_mul(rtm::quat_mul_vector3(rtm::vector_set(1.0f, 0.0f, 0.0f, 0.0f), turn), radius), rtm::vector_mul(capsule.direction, halfHeight), rtm::vector_mul(rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f, 0.0f), turn), radius), rtm::vector_set(rtm::vector_get_x(middle), rtm::vector_get_y(middle), rtm::vector_get_z(middle), 1.0f));
   const std::optional<rtm::matrix3x4f> newFrame = ManipulateFrame(frame, parent, m_ColliderTranslationStep, view, projection, position, size, isEnabled);
   if (!newFrame) {
      return false;
   }

   switch (m_Operation) {
      case Operation::Translate:
         capsule.middle = rtm::vector_set(rtm::vector_get_x(newFrame->w_axis), rtm::vector_get_y(newFrame->w_axis), rtm::vector_get_z(newFrame->w_axis), 0.0f);
         break;

      case Operation::Rotate:
         // Only the direction of the capsule matters: a turn about its own axis changes nothing,
         // and a sphere has no direction to turn.
         if (isSphere || halfLength <= s_MinColliderScale) {
            return false;
         }
         capsule.direction = rtm::vector_normalize3(newFrame->y_axis);
         break;

      case Operation::Scale: {
         // ImGuizmo gives each axis its length at the start of the drag times its scale, which
         // is 1 for the axes not being dragged, up to rounding. The radius follows whichever of
         // X and Z changed more (or of all three, for a sphere). The length follows Y, as what
         // is left of half the height once the new radius is taken off, unless Y did not
         // change, when the length stays as it was, so that changing the radius does not change
         // the length too. Scaling all three together scales the radius and length alike.
         const float startRadius = m_CapsuleDragStart.radius;
         const float startHalfLength = m_CapsuleDragStart.halfLength;
         const float x = rtm::vector_length3(newFrame->x_axis);
         const float y = rtm::vector_length3(newFrame->y_axis);
         const float z = rtm::vector_length3(newFrame->z_axis);
         const float startY = startHalfLength + startRadius;
         float newRadius = startRadius;
         float largestChange = s_ColliderScaleTolerance;
         for (const auto& [length, startLength] : {std::pair{x, startRadius}, std::pair{z, startRadius}, std::pair{isSphere ? y : startY, startY}}) {
            if (rtm::scalar_abs(length - startLength) > largestChange) {
               largestChange = rtm::scalar_abs(length - startLength);
               newRadius = length;
            }
         }
         capsule.radius = newRadius;
         capsule.halfLength = startHalfLength;
         if (!isSphere && rtm::scalar_abs(y - startY) > s_ColliderScaleTolerance) {
            capsule.halfLength = std::max(y - newRadius, 0.0f);
         }
         break;
      }
   }
   return true;
}


bool
TransformGizmo::IsOver() {
   return ImGuizmo::IsOver();
}


bool
TransformGizmo::IsUsing() const {
   ImGuizmo::PushID(this);
   const bool isUsing = ImGuizmo::IsUsing();
   ImGuizmo::PopID();
   return isUsing;
}


bool
TransformGizmo::IsAnyUsing() {
   return ImGuizmo::IsUsingAny();
}


TransformGizmo::Operation
TransformGizmo::GetOperation() const {
   return m_Operation;
}


void
TransformGizmo::SetOperation(const Operation operation) {
   m_Operation = operation;
}


TransformGizmo::Space
TransformGizmo::GetSpace() const {
   return m_Space;
}


void
TransformGizmo::SetSpace(const Space space) {
   m_Space = space;
}


void
TransformGizmo::SetSnapping(const bool isSnapping) {
   m_IsSnapping = isSnapping;
}

}
