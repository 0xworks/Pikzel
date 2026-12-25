#pragma once

#include "Pikzel/Scene/Entity.h"
#include "PikzelEd/GroupTransform.h"

#include <imgui.h>

#include <rtm/types.h>

#include <optional>
#include <span>

namespace Pikzel {

class Scene;
struct JiggleBonesCollider;
struct RagdollShape;

// The viewport's transform gizmo: handles drawn over the active entity that move, turn or
// scale the selection when dragged.
//
// ImGuizmo does the hard parts: drawing the handles at a constant size on screen, finding
// the one under the mouse, and turning a drag into a new matrix. It works on a world matrix,
// whereas the scene stores each entity's Transform relative to its parent, split into
// translation, rotation and scale. This class translates between the two:
//
//  1. the entity's world transform is computed from the Transforms
//     (Scene::ComputeWorldTransform), rather than read from WorldTransform, which may be a
//     frame old by now, and ImGuizmo is given its matrix;
//  2. ImGuizmo changes the matrix;
//  3. the part the operation changes (translation, rotation or scale) is read from the new
//     matrix into the world transform (see ApplyToTransform), which is then expressed
//     relative to the parent with RelativeTransform, and only that part of the entity's
//     Transform is written back.
//
// The world transform always has perpendicular axes, since the hierarchy never shears (see
// CombineTransforms), so reading a rotation or scale back from the matrix is exact, and so is
// going back to the parent's space. A matrix-only approach, multiplying by the inverse of the
// parent's world matrix, would produce shear under a non-uniformly scaled parent, which no
// Transform can store.
//
// Writing back only one part matters because a matrix does not hold a Transform exactly: the
// split into rotation and scale has choices in it (a mirror can go on any axis) and rounding
// errors. Moving an entity should change its translation and nothing else, not nudge its
// rotation by a rounding error every frame of the drag.
//
// ImGuizmo keeps its state in a global context, and BeginFrame must be called once per frame
// after ImGui::NewFrame. Each TransformGizmo pushes an ID of its own around its handles, so that
// one being dragged (in an asset editor's preview, say) is not taken for another (the
// viewport's) drawn in the same frame.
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

   // Draws the gizmo on active into the current window, over the viewport rectangle at
   // position (top-left, in screen coordinates) and size, and applies any drag to the
   // Transforms of entities, returning whether they changed. view and projection are those the
   // viewport renders with. When isEnabled is false the gizmo is drawn but ignores the mouse,
   // as while the camera is being moved.
   //
   // entities are the topmost of the selected ones (see GetTopmostEntities). Usually that is active
   // alone. Several are moved together, around active, keeping their places relative to each other
   // (see GroupTransform); active is then either one of them, or a descendant that is carried along.
   bool Draw(Scene& scene, Entity active, std::span<const Entity> entities, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, ImVec2 position, ImVec2 size, bool isEnabled);

   // Draws the gizmo for a jiggle collider (see JiggleBones) on joint, the joint's world
   // transform without scale, and applies any drag to the collider's Start, End and Radius,
   // returning whether they changed. The other arguments are as for Draw.
   //
   // The handles sit on a frame of the collider's own: at the middle of its capsule, with its Y
   // axis along the capsule (the joint's Y axis for a sphere, which has no direction), turned
   // from the joint's axes by the shortest arc, so that its X and Z axes follow the joint's.
   // Moving moves both ends; turning swings them about the middle; scaling along X or Z sets the
   // radius, and along Y the capsule's length. The frame's Y axis is scaled to half the
   // capsule's full height, caps included, rather than to half its length, so that a sphere,
   // whose length is 0, can be stretched into a capsule: a scale would leave a length of 0 as it
   // is. The work is done in the joint's space, so that a move adds exactly to the offsets and a
   // turn of the character does not leak into them.
   bool DrawCollider(JiggleBonesCollider& collider, const Transform& joint, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, ImVec2 position, ImVec2 size, bool isEnabled);

   // Draws the gizmo for a ragdoll bone's shape (see RagdollShape) on joint, the bone's joint
   // in the world, its scale the character's (uniform) scale, and applies any drag to the
   // shape, returning whether it changed. The other arguments are as for Draw.
   //
   // A capsule is handled as a jiggle collider is (see DrawCollider), its center and axis in
   // place of the ends. A sphere is a capsule of no length that does not turn, and scaling it
   // along any axis sets its radius. A box's handles sit on its own frame, its axes scaled by
   // its half extents: moving sets its center, turning its rotation, and scaling an axis that
   // axis's half extent.
   bool DrawRagdollShape(RagdollShape& shape, const Transform& joint, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, ImVec2 position, ImVec2 size, bool isEnabled);

   // Whether the mouse was over any gizmo's handle in the last frame, or one is being dragged.
   // Asked before Draw, to keep a click on the gizmo from also reaching the viewport behind
   // it.
   static bool IsOver();

   // Whether this gizmo's handle is being dragged. A drag changes the Transform over many
   // frames, and ends in the frame this becomes false.
   bool IsUsing() const;
   // Whether any gizmo's handle is being dragged.
   static bool IsAnyUsing();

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
   // Colliders are small, so they move in finer steps.
   float m_ColliderTranslationStep = 0.01f;

   // While several entities are dragged: where they were when the drag began, and where it has taken
   // the gizmo since.
   GroupTransform m_Group;
   Transform m_GroupPivot;

   // A capsule in its joint's space: its middle, the unit direction of its segment, half the
   // segment's length, and its radius.
   struct Capsule {
      rtm::vector4f middle;
      rtm::vector4f direction;
      float halfLength = 0.0f;
      float radius = 0.0f;
   };
   // The capsule's radius and half its length when the current drag began (see
   // ManipulateCapsule).
   struct CapsuleSize {
      float radius = 0.0f;
      float halfLength = 0.0f;
   };
   CapsuleSize m_CapsuleDragStart;

   // Lets ImGuizmo drag frame, given in parent's space, and returns it as dragged, back in
   // parent's space, or nothing if it was not dragged. translationStep is the move's snap.
   std::optional<rtm::matrix3x4f> ManipulateFrame(const rtm::matrix3x4f& frame, const rtm::matrix3x4f& parent, float translationStep, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, ImVec2 position, ImVec2 size, bool isEnabled);
   // Drags capsule, in parent's space, on the frame DrawCollider describes, returning whether it
   // changed. isSphere drops the length and the turn, and scales the radius along any axis.
   bool ManipulateCapsule(Capsule& capsule, bool isSphere, const rtm::matrix3x4f& parent, const rtm::matrix4x4f& view, const rtm::matrix4x4f& projection, ImVec2 position, ImVec2 size, bool isEnabled);
};

}
