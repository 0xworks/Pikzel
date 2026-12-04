using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// What gameplay does with a FootPlacement's legs: plant a foot itself.
//
// The generated half of FootPlacement has its settings (RayHeight, MaxFootAngle, Weight,
// BodyLowering and the rest). The legs are a list, which the generator leaves out, so planting a
// foot is a call, by the leg's index in the component's list: procedural stepping, for one, plants
// feet where it chooses rather than where the animation has them.
//
//    FootPlacement placement = Entity.Get<FootPlacement>();
//    placement.SetFootTarget(0, worldPosition, worldRotation, 1.0f);
//
// The target is the ankle's position and rotation in world space, exactly: foot placement does
// not lift it onto the ground under it, as it does an animated foot, but it does lower the body
// for a foot that is low, so the leg can reach, and keeps the toes out of a step (see "Gameplay
// targets" in src/Pikzel/Scene/FootPlacementSystem.h). Weight blends between the animation's foot
// (0) and the target (1). The target stays until it is set again; ClearFootTarget gives the foot
// back to the animation.
public readonly partial struct FootPlacement {
   public unsafe void SetFootTarget(int leg, Vector3 position, Quaternion rotation, float weight = 1.0f) {
      Bootstrap.Native.SetFootPlacementTarget(ScriptRuntime.RequireContext(), Entity.Handle, leg, &position, &rotation, weight);
   }

   public void ClearFootTarget(int leg) => SetFootTarget(leg, Vector3.Zero, Quaternion.Identity, 0.0f);
}

}
