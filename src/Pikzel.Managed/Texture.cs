using System;

namespace Pikzel {

// A texture asset: an image file compiled for the GPU, for drawing on the screen with Ui.Image.
//
// A Texture field is chosen in the editor, from the project's textures, and saved with the scene
// as the texture's asset id, as a Prefab field is.
public readonly struct Texture : IEquatable<Texture> {
   public static readonly Texture Null = default;

   public Texture(AssetId id) {
      Id = id;
   }

   public AssetId Id { get; }

   public bool IsNull => Id.IsNull;

   public bool Equals(Texture other) => Id == other.Id;

   public override bool Equals(object? other) => other is Texture value && Equals(value);

   public override int GetHashCode() => Id.GetHashCode();

   public override string ToString() => IsNull ? "Texture(null)" : $"Texture({Id})";

   public static bool operator ==(Texture left, Texture right) => left.Equals(right);

   public static bool operator !=(Texture left, Texture right) => !left.Equals(right);
}

}
