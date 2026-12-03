using Pikzel.Interop;

namespace Pikzel {

// The base class of every C# script: a class the Script component names, an instance of which the
// engine creates for each entity with that component while the game plays (see docs/Scripting.md).
//
//    public class Spinner : Script {
//       public float Speed = 1.0f;
//
//       protected override void OnUpdate(float deltaTime) {
//          Entity.Rotation *= Quaternion.CreateFromAxisAngle(Vector3.UnitY, Speed * deltaTime);
//       }
//    }
//
// A script class must be public, not abstract, and have a parameterless constructor. The engine
// calls, on the main thread:
//
//  - OnCreate, once, when play starts or the entity gets its Script during play, just after the
//    constructor. This is where to find other entities.
//  - OnFixedUpdate, at a fixed rate (the project's fixedUpdateRate, 60 a second unless it says
//    otherwise), as many times each frame as the clock has steps due: none in some frames,
//    several in others. For a simulation of the script's own, or logic that must come out the
//    same whatever the frame rate. Each frame's steps run together, before OnUpdate, with nothing
//    else in the engine moving between them: physics takes its own steps later in the frame (see
//    "Fixed steps" in docs/Scripting.md). Time.FixedStepFraction says how far the clock is into
//    the next step, for drawing what the steps moved smoothly between them.
//  - OnUpdate, every frame the game runs (not while it is paused), before animation and physics.
//    An instance created this frame is updated this frame too, after its OnCreate.
//  - OnDestroy, once, when the entity or its Script goes, or play stops. If the entity was
//    destroyed during the last frame, it is already gone, and Entity.IsValid is false.
//
// and, after the frame's animation and physics steps, for what happened in them (see "Animation
// events" and "Physics events" in docs/Scripting.md):
//
//  - OnAnimationEvent, when the Animator on the script's entity passes a clip event (a footstep,
//    say), or its graph enters or leaves a state.
//  - OnSensorEnter and OnSensorExit, when something enters or leaves a sensor (a Collider marked
//    as one). Both sides are told: the sensor's script, with the visitor as other, and the
//    visitor's, with the sensor.
//  - OnContactBegin and OnContactEnd, when two colliders start or stop touching, and
//    OnContactHit when they hit hard. Both entities' scripts are told.
//  - OnJointBreak, when a joint breaks: the script of the entity with the joint, and of the
//    entity it was tied to.
//
// Events come in one batch a frame, after every OnUpdate of that frame and the physics step:
// animation events first, in the order the Animator passed them, then physics events, in the
// order physics reported them within each kind (sensors, then contacts, then hits, then joint
// breaks). An event about an entity that has since been destroyed is not delivered, so other is
// always valid when a handler is called.
//
// When the game's scripts are rebuilt while it plays, hot reload replaces every instance with one
// of the rebuilt class (see "Hot reload" in docs/Scripting.md). That is neither a destroy nor a
// create: OnDestroy and OnCreate do not run, the entity is the same, and the instance's fields
// are carried over to the new one. Instead:
//
//  - OnBeforeReload runs on the old instance, just before its fields are saved: stop anything
//    that would keep the old code alive (a thread, a timer, a handler added to a static event),
//    and put anything else worth keeping into fields.
//  - OnAfterReload runs on the new instance, once its fields have been restored: start again
//    what OnBeforeReload stopped, and set up whatever the fields could not carry.
//
// Fields are carried over by name, when their type is still the same: every instance field of a
// supported type (numbers, bool, string, enums, the System.Numerics vectors and Quaternion,
// Entity, and the physics views of one, such as RigidBody), public or private, except readonly ones and those marked [NonSerialized]. Everything
// else, including static fields and references to other scripts, starts again from what the new
// class's constructor gives it.
//
// Public fields, and private ones marked [SerializeField], are exposed: the editor shows them,
// and values changed there are saved with the scene and set on the instance after its constructor
// and before OnCreate (see ScriptAttributes.cs). The constructor and field initialisers give the
// defaults, which the editor reads by making an instance with no entity: a constructor must not
// use the engine API, which is only usable from OnCreate on.
//
// An exception thrown from any of them is logged, with the entity and class, and the instance is
// disabled: it gets no more calls, OnDestroy included. Other scripts carry on.
public abstract class Script {
   // The entity this script is on, from the constructor on.
   //
   // A field rather than a property, so that Entity.Translation = ... works: Entity is a struct,
   // and C# does not allow setting a property of a struct returned by a property (only of one in
   // a variable or a field). It is readonly, set as the script is constructed (see
   // ScriptRuntime.Create), so a script cannot point itself at another entity.
   public readonly Entity Entity;

   protected Script() {
      Entity = ScriptRuntime.ConstructingEntity;
   }

   protected internal virtual void OnCreate() {}

   protected internal virtual void OnFixedUpdate(float fixedDeltaTime) {}

   protected internal virtual void OnUpdate(float deltaTime) {}

   // After animation and physics have moved everything this frame, and after the frame's event
   // handlers. For what follows where things ended up, such as a camera following a character:
   // in OnUpdate it would follow where the character was before physics moved it, a frame behind.
   protected internal virtual void OnLateUpdate(float deltaTime) {}

   protected internal virtual void OnDestroy() {}

   protected internal virtual void OnBeforeReload() {}

   protected internal virtual void OnAfterReload() {}

   protected internal virtual void OnAnimationEvent(AnimationEvent animationEvent) {}

   protected internal virtual void OnSensorEnter(Entity other) {}

   protected internal virtual void OnSensorExit(Entity other) {}

   protected internal virtual void OnContactBegin(Entity other) {}

   protected internal virtual void OnContactEnd(Entity other) {}

   protected internal virtual void OnContactHit(ContactHit hit) {}

   protected internal virtual void OnJointBreak(JointBreak jointBreak) {}
}

}
