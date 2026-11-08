#pragma once

#include "Pikzel/Scene/Entity.h"

#include <imgui.h>

#include <rtm/types.h>

namespace Pikzel {

class Scene;

// The viewport's transform gizmo: handles drawn over the selected entity that move, turn or
// scale it when dragged.
//
// ImGuizmo does the hard parts: drawing the handles at a constant size on screen, finding
// the one under the mouse, and turning a drag into a new matrix. It works on a world matrix,
// whereas the scene stores each entity's Transform relative to its parent, split into
// translation, rotation and scale. This class translates between the two:
//
//  1. the entity's world matrix is computed from the Transforms (Scene::ComputeWorldMatrix),
//     rather than read from WorldTransform, which may be a frame old by now;
//  2. ImGuizmo changes the world matrix;
//  3. the new matrix is taken back into the parent's space, by multiplying by the inverse of
//     the parent's world matrix, and only the part of the Transform that the operation
//     changes is written back (see ApplyToTransform).
//
// Writing back only one part matters because a matrix does not hold a Transform exactly: the
// split into rotation and scale has choices in it (a mirror can go on any axis) and rounding
// errors. Moving an entity should change its translation and nothing else, not nudge its
// rotation by a rounding error every frame of the drag.
//
// ImGuizmo keeps its state in a global context, so there is one gizmo, and BeginFrame must be
// called once per frame after ImGui::NewFrame.
class TransformGizmo {
public:
   enum class Operation {
      Translate,
      Rotate,
      Scale,
   };

   // The axes the handles follow: the world's, or the entity's own (turned with it). Scaling
   // is always along the entity's own axes, the only ones a Transform can scale along.
   enum class Space {
      World,
      Local,
   };

   TransformGizmo();

   // Starts ImGuizmo's frame, and applies the editor's colours and display scale to its
   // style.
   static void BeginFrame();

   // Draws the gizmo for entity into the current window, over the viewport rectangle at
   // position (top-left, in screen coordinates) and size, and applies any drag to the
   // entity's Transform, returning whether it changed. view and projection are those the
   // viewport renders with. When isEnabled is false the gizmo is drawn but ignores the mouse,
   // as while the camera is being moved.
   bool Draw(Scene& scene, Entity entity, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, ImVec2 position, ImVec2 size, bool isEnabled);

   // Whether the mouse was over a handle in the last frame, or a handle is being dragged.
   // Asked before Draw, to keep a click on the gizmo from also reaching the viewport behind
   // it.
   static bool IsOver();

   // Whether a handle is being dragged. A drag changes the Transform over many frames, and
   // ends in the frame this becomes false.
   static bool IsUsing();

   Operation GetOperation() const;
   void SetOperation(Operation operation);
   Space GetSpace() const;
   void SetSpace(Space space);

   // Snapping, while held: moves go in steps of the translation step, turns in steps of the
   // rotation step, and scales in steps of the scale step.
   void SetSnapping(bool isSnapping);

private:
   Operation m_Operation = Operation::Translate;
   Space m_Space = Space::World;
   bool m_IsSnapping = false;
   float m_TranslationStep = 0.25f;
   float m_RotationStepDegrees = 15.0f;
   float m_ScaleStep = 0.1f;
};

}
