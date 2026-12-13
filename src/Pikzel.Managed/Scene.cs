using System;

using Pikzel.Interop;

namespace Pikzel {

// A scene asset: a .pkscene file, which a script can ask to play in place of the one playing, such
// as a level's Next and Retry buttons:
//
//    public class LevelEnd : Script {
//       public Scene NextLevel;
//
//       private void OnNextPressed() {
//          NextLevel.Load();
//       }
//    }
//
// A Scene field is chosen in the editor, from the project's scenes, and saved with the scene as the
// scene's asset id, as a Prefab field is.
//
// Load does not change the scene at once. The rest of the frame runs, OnLateUpdate included, and
// then the program playing the game loads the scene (see "Changing scene" in Scene/World.h): a
// game's player behind its loading screen, and the editor from the scene's file as last saved, as
// if play had started in it; stopping play goes back to the scene being edited. Every
// script of the old scene gets its OnDestroy, and the new scene's start with OnCreate, as at the
// start of play; nothing carries over from one scene to the next.
public readonly struct Scene : IEquatable<Scene> {
   public static readonly Scene Null = default;

   public Scene(AssetId id) {
      Id = id;
   }

   public AssetId Id { get; }

   public bool IsNull => Id.IsNull;

   // Asks for this scene to play in place of the one playing, once this frame is over. Asking again
   // in the same frame changes which scene is loaded. Loading Null is refused (logged).
   public unsafe void Load() {
      AssetId id = Id;
      Bootstrap.Native.RequestSceneLoad(ScriptRuntime.RequireContext(), &id);
   }

   public bool Equals(Scene other) => Id == other.Id;

   public override bool Equals(object? other) => other is Scene value && Equals(value);

   public override int GetHashCode() => Id.GetHashCode();

   public override string ToString() => IsNull ? "Scene(null)" : $"Scene({Id})";

   public static bool operator ==(Scene left, Scene right) => left.Equals(right);

   public static bool operator !=(Scene left, Scene right) => !left.Equals(right);
}

}
