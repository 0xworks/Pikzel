using System;

namespace Pikzel {

// An audio clip asset: a sound file compiled for the mixer, for playing from an AudioEmitter with
// PlayOneShot.
//
// An AudioClip field is chosen in the editor, from the project's audio clips, and saved with the
// scene as the clip's asset id, as a Texture field is. A list of them is a set to choose from, such
// as a character's footsteps.
public readonly struct AudioClip : IEquatable<AudioClip> {
   public static readonly AudioClip Null = default;

   public AudioClip(AssetId id) {
      Id = id;
   }

   public AssetId Id { get; }

   public bool IsNull => Id.IsNull;

   public bool Equals(AudioClip other) => Id == other.Id;

   public override bool Equals(object? other) => other is AudioClip value && Equals(value);

   public override int GetHashCode() => Id.GetHashCode();

   public override string ToString() => IsNull ? "AudioClip(null)" : $"AudioClip({Id})";

   public static bool operator ==(AudioClip left, AudioClip right) => left.Equals(right);

   public static bool operator !=(AudioClip left, AudioClip right) => !left.Equals(right);
}

}
