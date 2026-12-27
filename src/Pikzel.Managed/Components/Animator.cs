using System;
using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// What gameplay changes on an Animator, its graph's inputs, triggers and targets, and the curves of
// the pose it made.
//
// The generated half of Animator has its settings (Graph, Clip, Speed, IsLooping,
// IsRootMotionApplied). What a game drives every frame is the graph: a locomotion blend space's
// speed, a jump trigger, a point for a hand to reach for. Those are kept on the Animator in maps,
// by input name, and in a list of triggers, which the generator leaves out, so this half is
// written by hand. It does what the C++ PlayerCharacter does to an Animator (see
// src/Pikzel/Gameplay/PlayerCharacter.cpp):
//
//    Animator animator = Entity.Get<Animator>();
//    animator.SetInput("Speed", speed);
//    if (Input.IsPressed("Jump")) {
//       animator.FireTrigger("Jump");
//    }
//
// An input's value stays set until it is set again, and is used from the graph's next update,
// which, as scripts run before animation, is later in the same frame. A trigger fires once, in
// that update. Names are the graph's own; one the graph does not have is kept and ignored, as in
// the editor. Names are encoded to UTF-8 on the stack, as Input's are, so these are fine to call
// every frame.
public readonly partial struct Animator {
   // Sets a Float input.
   public unsafe void SetInput(string name, float value) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         Bootstrap.Native.SetAnimatorFloat(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, value);
      }
   }

   // Sets a Bool input, which the Animator holds as 1 or 0.
   public void SetInput(string name, bool value) => SetInput(name, value ? 1.0f : 0.0f);

   // Sets a Vector3 input: a point or a direction in the skeleton's model space.
   public unsafe void SetInput(string name, Vector3 value) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         Bootstrap.Native.SetAnimatorVector3(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, &value);
      }
   }

   // Sets a Quaternion input.
   public unsafe void SetInput(string name, Quaternion value) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         Bootstrap.Native.SetAnimatorQuaternion(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, &value);
      }
   }

   // The value set for a Float (or Bool) input, if the Animator has one. If it has none, the graph
   // uses its own default, which the Animator does not know.
   public unsafe bool TryGetInput(string name, out float value) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      float result = 0.0f;
      bool isSet;
      fixed (byte* text = utf8) {
         isSet = Bootstrap.Native.GetAnimatorFloat(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, &result) != 0;
      }
      value = result;
      return isSet;
   }

   public unsafe bool TryGetInput(string name, out Vector3 value) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      Vector3 result = Vector3.Zero;
      bool isSet;
      fixed (byte* text = utf8) {
         isSet = Bootstrap.Native.GetAnimatorVector3(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, &result) != 0;
      }
      value = result;
      return isSet;
   }

   public unsafe bool TryGetInput(string name, out Quaternion value) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      Quaternion result = Quaternion.Identity;
      bool isSet;
      fixed (byte* text = utf8) {
         isSet = Bootstrap.Native.GetAnimatorQuaternion(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, &result) != 0;
      }
      value = result;
      return isSet;
   }

   // The value of a curve of the clips playing (see "Curves" in docs/Animation.md), blended as their
   // pose is, such as how firmly a hand should hold on. 0 if none of them has it, which is what a
   // clip without a curve counts as in a blend.
   //
   // Scripts run before animation, so in OnUpdate this is the pose of the frame before; in
   // OnLateUpdate it is this frame's.
   public unsafe float GetCurve(string name) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      float result = 0.0f;
      fixed (byte* text = utf8) {
         Bootstrap.Native.GetAnimatorCurve(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, &result);
      }
      return result;
   }

   // Fires a trigger input in the graph's next update: a state machine's transition waiting on it
   // is taken.
   public unsafe void FireTrigger(string name) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         Bootstrap.Native.FireAnimatorTrigger(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length);
      }
   }

   // Makes a target input follow an entity: the graph's Target Transform nodes read its world
   // transform each update, for IK to reach for. Entity.Null clears it.
   public unsafe void SetTarget(string name, Entity target) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         Bootstrap.Native.SetAnimatorTarget(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, target.Handle);
      }
   }

   // Makes a target input a fixed place in the world, for a point that is no entity: the spot on a
   // ledge a hand is pinned to. It takes precedence over a target entity set for the same input,
   // until cleared.
   public unsafe void SetTargetTransform(string name, Vector3 position, Quaternion rotation) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         Bootstrap.Native.SetAnimatorTargetTransform(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, &position, &rotation);
      }
   }

   // Removes the fixed transform of a target input, so it follows its entity again, if it has one.
   public unsafe void ClearTargetTransform(string name) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         Bootstrap.Native.SetAnimatorTargetTransform(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, null, null);
      }
   }

   // Sets where the character should be, in world space, when a warp window of this name ends:
   // the clip's root motion over the window is bent to arrive at position, facing rotation (see
   // MotionWarping.h). Set it before the move starts, and clear it once the move is done.
   public unsafe void SetWarpTarget(string name, Vector3 position, Quaternion rotation) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         Bootstrap.Native.SetAnimatorWarpTarget(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, &position, &rotation);
      }
   }

   // Removes the warp target of this name, so that its windows play as authored.
   public unsafe void ClearWarpTarget(string name) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         Bootstrap.Native.SetAnimatorWarpTarget(ScriptRuntime.RequireContext(), Entity.Handle, text, utf8.Length, null, null);
      }
   }
}

}
