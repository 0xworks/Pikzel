using Pikzel.Interop;

namespace Pikzel {

// Which camera the scene is seen from while the game runs: the engine's camera stack (see
// CameraSystem.h and "Cameras" in docs/Scripting.md).
//
// The active camera is the one pushed most recently that is still pushed, or the scene's primary
// camera when none is. Something that wants the view for a while, such as a cutscene or a
// vehicle, pushes its own camera and removes it when it is done; it never has to know which
// camera was active before, or what other scripts have pushed.
//
// This is a static class named Cameras rather than members of Camera, because Camera is the
// generated wrapper of one entity's Camera component (its lens and exposure), while the stack
// belongs to the world, not to any camera. It sits beside Time and Input, which are world state
// too.
public static class Cameras {
   // The camera the scene is seen from, or Entity.Null if the scene has no camera. Steering by it
   // (moving relative to where the camera looks) keeps working when a cutscene or another script
   // switches cameras.
   public static unsafe Entity Active => new(Bootstrap.Native.GetActiveCamera(ScriptRuntime.RequireContext()));

   // Makes camera the active camera until it is removed or another is pushed. A camera already
   // pushed moves to the top. camera should have a Camera component; one without is passed over
   // until it has one.
   public static unsafe void Push(Entity camera) {
      Bootstrap.Native.PushCamera(ScriptRuntime.RequireContext(), camera.Handle);
   }

   // Withdraws camera's request for the view, wherever it is in the stack, so requests can end in
   // any order. Does nothing if it is not pushed. Play stopping clears the stack.
   public static unsafe void Remove(Entity camera) {
      Bootstrap.Native.RemoveCamera(ScriptRuntime.RequireContext(), camera.Handle);
   }
}

}
