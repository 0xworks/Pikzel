using System;
using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// Which way a ragdoll lies, by its pelvis: for choosing a get-up (Ragdoll.TryGetFacing).
public enum RagdollFacing {
   // On its back.
   Up,
   // On its front.
   Down,
}

// A character's ragdoll: an entity with a Ragdoll component (see "Ragdolls" in docs/Physics.md).
//
// Switching it on is setting IsSimulated, from the generated half; this half pushes its bones
// about. A hit from a ray or sphere cast says which bone it struck (PhysicsHit.Bone), so a shot
// can switch a character to its ragdoll and push the bone it hit, in the same frame:
//
//    if (Physics.CastRay(origin, direction, 100.0f, out PhysicsHit hit) && hit.Bone >= 0) {
//       Ragdoll ragdoll = hit.Entity.Get<Ragdoll>();
//       ragdoll.IsSimulated = true;
//       ragdoll.ApplyImpulse(hit.Bone, direction * 50.0f, hit.Point);
//    }
//
// Bones are numbered as the ragdoll asset lists them; FindBone finds one by its joint's name.
// They come from the asset, which is loaded the first time the ragdoll is updated, so a ragdoll
// has no bones in the frame it is added. Impulses are kept until the frame's physics step and
// given to the bones then, once they are simulating: one to a ragdoll that is not simulating by
// then is dropped. For many characters at once, Physics.Blast.
//
// A powered ragdoll (IsPowered) keeps animating, with the bones its PoweredMask chooses simulated
// and driven towards the animated pose, so a hit makes the character flinch rather than fall:
// an impulse to it is given to its simulated bones at once, and drops its strength to HitStrength
// for RecoveryTime while it pulls back into the animation (Recovery says how far it has got). A
// hit that knocks a bone further than FallDeviation from the animation switches IsSimulated on,
// and the character falls as a limp ragdoll would:
//
//    ragdoll.IsPowered = true;
//    ragdoll.FallDeviation = 0.5f;
//    ...
//    ragdoll.ApplyImpulse(hit.Bone, direction * 30.0f, hit.Point);
//    if (ragdoll.IsSimulated) { /* it fell: get up later */ }
//
// Strength blends the whole body's muscle tone from 0 (hanging limp from the animated pelvis) to
// 1, to tire a character, say. See "Powered ragdolls" in docs/Physics.md.
//
// This is the hand-written half of the Ragdoll component. Its settings (Asset, IsSimulated,
// BlendInTime and the rest) are in the generated half (Generated/Components.g.cs).
public readonly partial struct Ragdoll {
   // Whether the entity has a Ragdoll component. Unlike using a missing one, asking does not log.
   public bool Exists => Entity.Has<Ragdoll>();

   // How many bones the ragdoll has: 0 until its asset is loaded.
   public unsafe int BoneCount {
      get {
         int count = 0;
         Bootstrap.Native.GetRagdollBoneCount(ScriptRuntime.RequireContext(), Entity.Handle, &count);
         return count;
      }
   }

   // The bone for the skeleton joint named name, or -1 if the ragdoll has none (or no asset yet).
   // Look bones up once and keep the numbers, as for collision layers.
   public unsafe int FindBone(string name) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         return Bootstrap.Native.FindRagdollBone(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length);
      }
   }

   // The name of a bone's joint, or null if there is no such bone.
   public unsafe string? GetBoneName(int bone) {
      byte* name = null;
      int length = 0;
      if (Bootstrap.Native.GetRagdollBoneName(ScriptRuntime.RequireContext(), Entity.Handle, bone, &name, &length) == 0) {
         return null;
      }
      return Bootstrap.StringFromNative(name, length);
   }

   // Where a bone's body is, in world space (its joint's position and rotation), while the
   // ragdoll has bodies: from when it is first simulated until it is switched off and blended out.
   public unsafe bool TryGetBonePose(int bone, out Vector3 position, out Quaternion rotation) {
      Vector3 p = default;
      Quaternion r = Quaternion.Identity;
      bool isFound = Bootstrap.Native.GetRagdollBonePose(ScriptRuntime.RequireContext(), Entity.Handle, bone, &p, &r) != 0;
      position = p;
      rotation = r;
      return isFound;
   }

   // Pushes a bone through its centre of mass, with an impulse in newton seconds, at the next
   // physics step (see above).
   public unsafe void ApplyImpulse(int bone, Vector3 impulse) {
      Bootstrap.Native.ApplyRagdollImpulse(ScriptRuntime.RequireContext(), Entity.Handle, bone, &impulse, null);
   }

   // As above, through point, in world space: off the centre of mass, it spins the bone too.
   public unsafe void ApplyImpulse(int bone, Vector3 impulse, Vector3 point) {
      Bootstrap.Native.ApplyRagdollImpulse(ScriptRuntime.RequireContext(), Entity.Handle, bone, &impulse, &point);
   }

   // Spins a bone, with an angular impulse in newton metre seconds about an axis in world space.
   public unsafe void ApplyAngularImpulse(int bone, Vector3 impulse) {
      Bootstrap.Native.ApplyRagdollAngularImpulse(ScriptRuntime.RequireContext(), Entity.Handle, bone, &impulse);
   }

   // Switches the ragdoll on in the pose the skeleton has this frame, from animation or from joint
   // overrides, moving as it would have to have been in earlierPose, elapsed seconds before. For a
   // script that poses the character itself and knows how it moves, a fall already under way, say:
   // set the joints to where they are now, and pass where they were a moment ago.
   //
   //    skeleton.SetJointTransforms(now);
   //    ragdoll.StartMoving(justBefore, 0.01f);
   //
   // Setting IsSimulated carries on with the speed the bodies had from following the animation,
   // which is out for a frame when frames are uneven. This has the speed given, whatever the frame's
   // length, and the first frame drawn is the pose itself. earlierPose has every joint, in model
   // space as SkeletonPose.GetJointTransforms gives them, where the character stands now. Impulses
   // given in the same frame are added. Returns false, changing nothing, if the pose does not have
   // the skeleton's joints or elapsed is not above zero. A ragdoll already simulating goes on as it was.
   public unsafe bool StartMoving(ReadOnlySpan<JointTransform> earlierPose, float elapsed) {
      fixed (JointTransform* data = earlierPose) {
         return Bootstrap.Native.StartRagdollMoving(ScriptRuntime.RequireContext(), Entity.Handle, data, earlierPose.Length, elapsed) != 0;
      }
   }

   // Which way the ragdoll lies, while it has bodies.
   public unsafe bool TryGetFacing(out RagdollFacing facing) {
      int value = 0;
      bool isFound = Bootstrap.Native.GetRagdollFacing(ScriptRuntime.RequireContext(), Entity.Handle, &value) != 0;
      facing = value == 0 ? RagdollFacing.Up : RagdollFacing.Down;
      return isFound;
   }
}

}
