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
// Mode says what drives the character, and a script changes it at any time:
//
//  - Animated: animation has the whole body.
//  - Powered: animation still drives the character, but physics moves the bones in PoweredMask,
//    and their muscles pull them towards the animation. A hit makes the character flinch.
//  - Falling: physics has the whole body.
//
// Strength is how hard the muscles pull, in Powered and Falling alike, from 0 (limp) to 1 (full).
// It is 1 by default, so a script that makes a character fall says how: 0 drops it limp, and about
// 0.3 has it brace, for FadeTime seconds. This half of the component pushes the bones about. A hit
// from a ray or sphere cast says which bone it struck (PhysicsHit.Bone), so a shot can drop a
// character and push the bone it hit, in the same frame:
//
//    if (Physics.CastRay(origin, direction, 100.0f, out PhysicsHit hit) && hit.Bone >= 0) {
//       Ragdoll ragdoll = hit.Entity.Get<Ragdoll>();
//       ragdoll.Strength = 0.0f;
//       ragdoll.Mode = RagdollMode.Falling;
//       ragdoll.ApplyImpulse(hit.Bone, direction * 50.0f, hit.Point);
//    }
//
// To get it up again, set Mode back to Animated or Powered (and Strength to 1): the pose blends from
// where the body lay to the animation over BlendOutTime. A character set to Powered starts to
// flinch at hits once that blend is over.
//
// While Powered, an impulse is given to the simulated bones at once, and drops the strength to
// HitStrength of itself for RecoveryTime, while the character pulls back into the animation
// (Recovery says how far it has got). A hit that throws a bone further than KnockdownDistance from
// the animation knocks the character down: the engine sets Mode to Falling. It falls with
// KnockdownStrength, which is 0 by default, and Strength is left alone. So one line gets it up as
// it was:
//
//    ragdoll.Mode = RagdollMode.Powered;
//    ragdoll.KnockdownDistance = 0.5f;
//    ...
//    ragdoll.ApplyImpulse(hit.Bone, direction * 30.0f, hit.Point);
//    ...
//    if (ragdoll.IsKnockedDown && _downTime > 2.0f) {
//       ragdoll.Mode = RagdollMode.Powered;
//    }
//
// Bones are numbered as the ragdoll asset lists them; FindBone finds one by its joint's name.
// They come from the asset, which is loaded the first time the ragdoll is updated, so a ragdoll
// has no bones in the frame it is added. Impulses are kept until the frame's physics step and
// given to the bones then: one to a character that is Animated by then is dropped. For many
// characters at once, Physics.Blast.
//
// This is the hand-written half of the Ragdoll component. Its settings (Asset, Mode,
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
   // ragdoll has bodies: while Powered or Falling, and while Animated too if
   // IsKinematicWhenAnimated is on.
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

   // Makes the character fall (Mode becomes Falling, with Strength) from this frame's pose, at the speed that would take the skeleton from
   // earlierPose to that pose in elapsed seconds. Use it when a script poses a fall itself and
   // knows how fast the character is moving. Set the joints to where they are now, then pass where
   // they were a moment ago:
   //
   //    skeleton.SetJointTransforms(now);
   //    ragdoll.StartMoving(justBefore, 0.01f);
   //
   // Setting Mode instead keeps the speed the bodies had from following the animation, which
   // can be wrong when frames are uneven. StartMoving gives the right speed in a frame of any
   // length, and the first frame is drawn exactly in the pose.
   //
   // earlierPose has every joint, in model space as SkeletonPose.GetJointTransforms gives them,
   // relative to where the character stands now. Impulses given in the same frame are added. A
   // character that is already falling is not changed. Returns false, and changes nothing, if
   // earlierPose does not have the skeleton's joints or elapsed is not above zero.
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
