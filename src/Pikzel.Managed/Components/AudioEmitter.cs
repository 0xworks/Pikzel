using Pikzel.Interop;

namespace Pikzel {

// What gameplay does with an AudioEmitter: play its clip, and stop it.
//
// The generated half of AudioEmitter has its settings (Clip, Volume, Pitch, IsLooping, IsSpatial
// and the rest). Playing is not a setting but something that happens, so it is a call, as it is in
// C++ (AudioSystem::Play): a footstep, a gunshot, a door. Each Play starts a new voice of the clip,
// overlapping any still playing, from where the emitter is drawn this frame; a spatial one is
// heard from there as it plays, following the entity if it moves. A sound that should come from a
// point, such as a gun's muzzle, comes from an emitter on an entity placed there.
//
//    Entity.FindChild("ShotSound").Get<AudioEmitter>().Play();
//
// The sound starts at the end of the frame (see World.h), so every sound asked for in a frame is
// heard together.
public readonly partial struct AudioEmitter {
   public unsafe void Play() => Bootstrap.Native.PlayAudio(ScriptRuntime.RequireContext(), Entity.Handle);

   // Fades out every voice the emitter is playing.
   public unsafe void Stop() => Bootstrap.Native.StopAudio(ScriptRuntime.RequireContext(), Entity.Handle);

   // Whether the emitter has a voice playing, or asked for and not yet started.
   public unsafe bool IsPlaying {
      get {
         int isPlaying = 0;
         Bootstrap.Native.IsAudioPlaying(ScriptRuntime.RequireContext(), Entity.Handle, &isPlaying);
         return isPlaying != 0;
      }
   }
}

}
