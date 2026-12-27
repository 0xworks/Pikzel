using System;
using System.Globalization;
using System.Numerics;

using Pikzel;

// Scripts for the tests of fixed steps, the time scale, skeleton poses and animation events
// (tests/Scripting/ScriptSystemTests.cpp). As in TestScripts.cs, they report what they see
// through Log, in lines the tests look for.
namespace Tests {

// Logs each fixed step and each update, so that a test can see how many steps each frame took,
// and that they came before the update.
public class FixedStepScript : Script {
   protected override void OnFixedUpdate(float fixedDeltaTime) {
      Log.Info(string.Format(CultureInfo.InvariantCulture, "Fixed {0} step={1:F3} time={2:F3}", Entity.Name, fixedDeltaTime, Time.FixedDeltaTime));
   }

   protected override void OnUpdate(float deltaTime) {
      Log.Info(string.Format(CultureInfo.InvariantCulture, "Fixed {0} update fraction={1:F2}", Entity.Name, Time.FixedStepFraction));
   }
}


// Throws in its first fixed step, to check that it is disabled for the rest of the frame.
public class ThrowingFixedStepScript : Script {
   protected override void OnFixedUpdate(float fixedDeltaTime) {
      Log.Info("ThrowingFixed step");
      throw new InvalidOperationException("Deliberate fixed step failure");
   }
}


// Logs the clock every frame. In its first frame it sets the time scale to a half, reads it back,
// and tries a negative scale, which is refused.
public class TimeScaleScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      Log.Info(string.Format(CultureInfo.InvariantCulture, "TimeScale delta={0:F3} unscaled={1:F3} scale={2:F2}", Time.DeltaTime, Time.UnscaledDeltaTime, Time.TimeScale));
      if (_frame++ == 0) {
         Time.TimeScale = 0.5f;
         Time.TimeScale = -1.0f;
         Log.Info(string.Format(CultureInfo.InvariantCulture, "TimeScale set={0:F2}", Time.TimeScale));
      }
   }
}


// Reads and overrides the joints of the skeleton on its entity: a chain of Root, Middle and Tip.
// Once the skeleton has loaded, it reports the joints, overrides Middle and reads it back, then
// tries a batch with a joint out of range and a transform that is not finite, both refused
// whole. The next two frames it overrides the whole skeleton in one call, and the one after,
// clears every override.
public class SkeletonScript : Script {
   private bool _isStarted;
   private int _frame;

   private static string Format(Vector3 vector) => string.Format(CultureInfo.InvariantCulture, "({0:F2},{1:F2},{2:F2})", vector.X, vector.Y, vector.Z);

   protected override void OnUpdate(float deltaTime) {
      SkeletonPose skeleton = Entity.Get<SkeletonPose>();
      if (skeleton.JointCount == 0) {
         return;
      }
      if (!_isStarted) {
         _isStarted = true;
         int middle = skeleton.FindJoint("Middle");
         Log.Info($"Skeleton count={skeleton.JointCount} middle={middle} missing={skeleton.FindJoint("Missing")} name={skeleton.GetJointName(2)} none={skeleton.GetJointName(3) ?? "null"}");
         Log.Info($"Skeleton before={Format(skeleton.GetJointTransform(middle).Translation)}");
         skeleton.SetJointTransform(middle, new JointTransform(new Vector3(1.0f, 1.0f, 0.0f), Quaternion.Identity));
         Log.Info($"Skeleton after={Format(skeleton.GetJointTransform(middle).Translation)}");

         var transforms = new JointTransform[] { JointTransform.Identity, JointTransform.Identity };
         bool isOutOfRangeSet = skeleton.SetJointTransforms(new[] { 0, 5 }, transforms);
         transforms[1].Translation = new Vector3(float.NaN, 0.0f, 0.0f);
         bool isNaNSet = skeleton.SetJointTransforms(transforms);
         Span<JointTransform> read = stackalloc JointTransform[3];
         bool isRead = skeleton.GetJointTransforms(0, read);
         Log.Info($"Skeleton outOfRange={isOutOfRangeSet} nan={isNaNSet} read={isRead} middle={Format(read[1].Translation)}");
         return;
      }
      if (++_frame > 2) {
         skeleton.ClearJointOverrides();
         return;
      }
      var pose = new JointTransform[skeleton.JointCount];
      for (int i = 0; i < pose.Length; ++i) {
         pose[i] = new JointTransform(new Vector3(0.0f, 0.0f, i), Quaternion.Identity);
      }
      skeleton.SetJointTransforms(pose);
   }
}


// Logs every animation event it is told of, so that a test can check their order, names and
// clips, and that each comes in the frame its Animator passed it.
public class AnimationEventScript : Script {
   protected override void OnAnimationEvent(AnimationEvent animationEvent) {
      Log.Info($"AnimationEvent {Entity.Name} {animationEvent.Kind} {animationEvent.Name} clip={animationEvent.Clip}");
      if (animationEvent.Kind == AnimationEventKind.StateEntered) {
         Log.Info($"TimeInState {(int)MathF.Round(animationEvent.TimeInState * 1000.0f)} ms");
      }
   }
}

}
