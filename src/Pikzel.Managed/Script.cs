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
//  - OnUpdate, every frame the game runs (not while it is paused), before animation and physics.
//    An instance created this frame is updated this frame too, after its OnCreate.
//  - OnDestroy, once, when the entity or its Script goes, or play stops. If the entity was
//    destroyed during the last frame, it is already gone, and Entity.IsValid is false.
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

   protected internal virtual void OnUpdate(float deltaTime) {}

   protected internal virtual void OnDestroy() {}
}

}
