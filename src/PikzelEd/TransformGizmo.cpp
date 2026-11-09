#include "PikzelEd/TransformGizmo.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>
#include <ImGuizmo.h>

#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <array>

namespace Pikzel {

namespace {

// Scales closer to zero than this are left alone when separating rotation from scale.
constexpr float s_MinScale = 1e-6f;


// ImGuizmo takes matrices as 16 floats, row after row. With RTM's row-vector convention,
// rows are the matrix's axes, followed by the translation: the same layout ImGuizmo expects.
using FloatMatrix = std::array<float, 16>;


FloatMatrix ToFloats(const rtm::matrix4x4f& matrix) {
   FloatMatrix floats{};
   rtm::vector_store(matrix.x_axis, &floats[0]);
   rtm::vector_store(matrix.y_axis, &floats[4]);
   rtm::vector_store(matrix.z_axis, &floats[8]);
   rtm::vector_store(matrix.w_axis, &floats[12]);
   return floats;
}


// A 3x4 matrix leaves the fourth column implicit: 0 for the axes, 1 for the translation.
FloatMatrix ToFloats(const rtm::matrix3x4f& matrix) {
   FloatMatrix floats = ToFloats(rtm::matrix4x4f{matrix.x_axis, matrix.y_axis, matrix.z_axis, matrix.w_axis});
   floats[3] = 0.0f;
   floats[7] = 0.0f;
   floats[11] = 0.0f;
   floats[15] = 1.0f;
   return floats;
}


rtm::matrix3x4f ToAffineMatrix(const FloatMatrix& floats) {
   return rtm::matrix_set(rtm::vector_load(&floats[0]), rtm::vector_load(&floats[4]), rtm::vector_load(&floats[8]), rtm::vector_load(&floats[12]));
}


ImGuizmo::OPERATION ToImGuizmo(const TransformGizmo::Operation operation) {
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
void ApplyToTransform(const TransformGizmo::Operation operation, const rtm::matrix3x4f& matrix, Transform& transform) {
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


void TransformGizmo::BeginFrame() {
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


bool TransformGizmo::Draw(Scene& scene, const Entity entity, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, const ImVec2 position, const ImVec2 size, const bool isEnabled) {
   const Entity parent = scene.GetParent(entity);
   const Transform parentWorld = parent.IsNull() ? Transform{} : scene.ComputeWorldTransform(parent);
   Transform world = scene.ComputeWorldTransform(entity);

   const FloatMatrix viewFloats = ToFloats(view);
   const FloatMatrix projectionFloats = ToFloats(projection);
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
   const bool isChanged = ImGuizmo::Manipulate(viewFloats.data(), projectionFloats.data(), ToImGuizmo(m_Operation), mode, worldFloats.data(), nullptr, m_IsSnapping ? snap.data() : nullptr);
   if (!isChanged) {
      return false;
   }

   // The change is applied to the world transform, which is then expressed relative to the
   // parent. Only the part the operation changes is copied into the entity's Transform: the
   // others come back from RelativeTransform equal up to rounding, and writing them would
   // nudge them a little on every frame of a drag.
   ApplyToTransform(m_Operation, ToAffineMatrix(worldFloats), world);
   Transform& local = scene.Get<Transform>(entity);
   const Transform newLocal = RelativeTransform(world, parentWorld, local);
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


bool TransformGizmo::IsOver() {
   return ImGuizmo::IsOver();
}


bool TransformGizmo::IsUsing() {
   return ImGuizmo::IsUsing();
}


TransformGizmo::Operation TransformGizmo::GetOperation() const {
   return m_Operation;
}


void TransformGizmo::SetOperation(const Operation operation) {
   m_Operation = operation;
}


TransformGizmo::Space TransformGizmo::GetSpace() const {
   return m_Space;
}


void TransformGizmo::SetSpace(const Space space) {
   m_Space = space;
}


void TransformGizmo::SetSnapping(const bool isSnapping) {
   m_IsSnapping = isSnapping;
}

}
