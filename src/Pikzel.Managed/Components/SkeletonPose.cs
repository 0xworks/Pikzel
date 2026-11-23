using System;
using System.Numerics;
using System.Runtime.InteropServices;

using Pikzel.Interop;

namespace Pikzel {

// A joint's transform in its skeleton's model space: the space of the entity with the
// SkeletonPose (see SkeletonPose below). Matches the engine's ScriptTransform, as Entity's own
// transforms do.
[StructLayout(LayoutKind.Sequential)]
public struct JointTransform {
   public Vector3 Translation;
   public Quaternion Rotation;
   public Vector3 Scale;

   public JointTransform(Vector3 translation, Quaternion rotation) {
      Translation = translation;
      Rotation = rotation;
      Scale = Vector3.One;
   }

   public JointTransform(Vector3 translation, Quaternion rotation, Vector3 scale) {
      Translation = translation;
      Rotation = rotation;
      Scale = scale;
   }

   public static JointTransform Identity => new(Vector3.Zero, Quaternion.Identity);
}

// Procedural animation: a skeleton's joints, read and set from a script (see "Procedural
// animation" in docs/Scripting.md).
//
// Joints are not entities. They are numbered as the skeleton lists them, parents first, and found
// by name with FindJoint, once, in OnCreate or when the skeleton has loaded; keep the numbers. A
// skeleton has no joints until its asset has loaded, which may be a frame or two after play
// starts: JointCount is 0 until then, and setting joints does nothing.
//
// Setting a joint overrides it: the engine poses the skeleton as usual (its rest pose, then any
// Animator's clip or graph), then sets each overridden joint to the transform given, every frame,
// until the override is cleared. A joint not overridden keeps its place relative to its parent, so
// it follows an overridden parent. Overrides are applied after scripts run and before physics,
// so a ragdoll that is following the animation follows them, and foot placement adjusts them.
//
// Transforms are in model space, the SkeletonPose entity's: to place a joint at a world position
// and rotation, take them into that entity's space first (here for an entity without scale):
//
//    SkeletonPose skeleton = Entity.Get<SkeletonPose>();
//    Quaternion toModel = Quaternion.Inverse(skeleton.Entity.WorldRotation);
//    Vector3 position = Vector3.Transform(worldPosition - skeleton.Entity.WorldTranslation, toModel);
//    skeleton.SetJointTransform(_head, new JointTransform(position, toModel * worldRotation));
//
// To pose a whole skeleton from a simulation, set every joint in one call, which crosses into
// the engine once rather than once per joint (SetJointTransforms).
//
// This is the hand-written half of the SkeletonPose component. Its Skeleton is in the generated
// half (Generated/Components.g.cs).
public readonly partial struct SkeletonPose {
   // How many joints the skeleton has: 0 while it loads.
   public unsafe int JointCount {
      get {
         int count = 0;
         Bootstrap.Native.GetSkeletonJointCount(ScriptRuntime.RequireContext(), Entity.Handle, &count);
         return count;
      }
   }

   // The joint named name, or -1 if the skeleton has none (or has not loaded yet).
   public unsafe int FindJoint(string name) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         return Bootstrap.Native.FindSkeletonJoint(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length);
      }
   }

   // A joint's name, or null if there is no such joint.
   public unsafe string? GetJointName(int joint) {
      byte* name = null;
      int length = 0;
      if (Bootstrap.Native.GetSkeletonJointName(ScriptRuntime.RequireContext(), Entity.Handle, joint, &name, &length) == 0) {
         return null;
      }
      return Bootstrap.StringFromNative(name, length);
   }

   // A joint's transform: its override, if one is set (so a script reads back what it set this
   // frame), or else where the joint was when the skeleton was last posed. In OnUpdate, that is
   // last frame's final pose, after animation, ragdolls and foot placement. Identity if there is
   // no such joint.
   public unsafe JointTransform GetJointTransform(int joint) {
      JointTransform transform = JointTransform.Identity;
      Bootstrap.Native.GetSkeletonJointTransforms(ScriptRuntime.RequireContext(), Entity.Handle, joint, 1, &transform);
      return transform;
   }

   // Reads transforms.Length joints from first, as GetJointTransform does each. Returns false,
   // leaving transforms as they were, if any of them is not a joint.
   public unsafe bool GetJointTransforms(int first, Span<JointTransform> transforms) {
      fixed (JointTransform* data = transforms) {
         return Bootstrap.Native.GetSkeletonJointTransforms(ScriptRuntime.RequireContext(), Entity.Handle, first, transforms.Length, data) != 0;
      }
   }

   // Overrides a joint (see above). The rotation is made unit length. A transform that is not
   // finite, or a rotation of zero, is refused, and logged.
   public unsafe void SetJointTransform(int joint, JointTransform transform) {
      Bootstrap.Native.SetSkeletonJointTransforms(ScriptRuntime.RequireContext(), Entity.Handle, &joint, &transform, 1);
   }

   // Overrides the first transforms.Length joints, joint i with transforms[i]: a whole skeleton
   // in one call. Returns false, setting none, if any is refused, or there are more transforms
   // than joints.
   public unsafe bool SetJointTransforms(ReadOnlySpan<JointTransform> transforms) {
      fixed (JointTransform* data = transforms) {
         return Bootstrap.Native.SetSkeletonJointTransforms(ScriptRuntime.RequireContext(), Entity.Handle, null, data, transforms.Length) != 0;
      }
   }

   // Overrides joints[i] with transforms[i], for when a script drives only some joints. Returns
   // false, setting none, if any is refused.
   public unsafe bool SetJointTransforms(ReadOnlySpan<int> joints, ReadOnlySpan<JointTransform> transforms) {
      if (joints.Length != transforms.Length) {
         throw new ArgumentException("There must be one transform for each joint.", nameof(transforms));
      }
      fixed (int* indices = joints)
      fixed (JointTransform* data = transforms) {
         return Bootstrap.Native.SetSkeletonJointTransforms(ScriptRuntime.RequireContext(), Entity.Handle, indices, data, transforms.Length) != 0;
      }
   }

   // Gives a joint back to animation.
   public unsafe void ClearJointOverride(int joint) {
      Bootstrap.Native.ClearSkeletonJointOverrides(ScriptRuntime.RequireContext(), Entity.Handle, &joint, 1);
   }

   // Gives every joint back to animation.
   public unsafe void ClearJointOverrides() {
      Bootstrap.Native.ClearSkeletonJointOverrides(ScriptRuntime.RequireContext(), Entity.Handle, null, 0);
   }
}

}
