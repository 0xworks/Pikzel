using Pikzel.Interop;

namespace Pikzel {

// The buses the game's sounds are mixed in. Each AudioEmitter plays into one (its Bus), and all of
// them into the Master, so an options screen's sliders are
//
//    Audio.Master.Volume = masterSlider;
//    Audio.Music.Volume = musicSlider;
//    Audio.Music.IsMuted = !isMusicOn;
//
// Buses keep their volumes when another scene is loaded, and go back to 1, unmuted, when play stops.
// They are not saved: a game that has options saves them itself (see SaveData), and sets the
// volumes when it starts.
public static class Audio {
   public static AudioBus Master { get; } = new(AudioEmitterBus.Master);
   public static AudioBus Music { get; } = new(AudioEmitterBus.Music);
   public static AudioBus Effects { get; } = new(AudioEmitterBus.Effects);
   public static AudioBus Voice { get; } = new(AudioEmitterBus.Voice);
   public static AudioBus Interface { get; } = new(AudioEmitterBus.Interface);
}

// One of the buses (see Audio), or the one an emitter plays into:
//
//    new AudioBus(emitter.Bus).Volume = 0.5f;
//
// A class, though it holds only a number, because C# does not allow setting a property of a struct
// that another property returns, as Audio.Music.Volume = 0.5f does.
public sealed class AudioBus(AudioEmitterBus id) {
   // A linear factor: 1 plays the bus as the project mixes it, 0.5 about 6 dB quieter. It
   // multiplies the volume the project gives the bus (in the editor's Mixer panel), so 1 is right
   // for a slider at full. Changes are smoothed, so setting it every frame fades without clicks. A
   // volume that is negative or not finite is refused, and logged.
   public unsafe float Volume {
      get {
         float volume = 1.0f;
         int isMuted = 0;
         Bootstrap.Native.GetAudioBus(ScriptRuntime.RequireContext(), (int)id, &volume, &isMuted);
         return volume;
      }
      set => Bootstrap.Native.SetAudioBusVolume(ScriptRuntime.RequireContext(), (int)id, value);
   }

   // Silences the bus, keeping its Volume for when it is heard again. Its sounds carry on unheard.
   public unsafe bool IsMuted {
      get {
         float volume = 1.0f;
         int isMuted = 0;
         Bootstrap.Native.GetAudioBus(ScriptRuntime.RequireContext(), (int)id, &volume, &isMuted);
         return isMuted != 0;
      }
      set => Bootstrap.Native.SetAudioBusMuted(ScriptRuntime.RequireContext(), (int)id, value ? 1 : 0);
   }
}

}
