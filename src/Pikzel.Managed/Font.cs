using System;

namespace Pikzel {

// A font asset: a TrueType or OpenType file compiled into a signed distance field atlas (see
// UI/Font.h), for drawing text in with Ui.Text. Text given Font.Null is drawn in the engine's own font,
// Noto Sans.
//
// A Font field is chosen in the editor, from the project's fonts, and saved with the scene as the
// font's asset id, as a Prefab field is.
public readonly struct Font : IEquatable<Font> {
   public static readonly Font Null = default;

   public Font(AssetId id) {
      Id = id;
   }

   public AssetId Id { get; }

   public bool IsNull => Id.IsNull;

   public bool Equals(Font other) => Id == other.Id;

   public override bool Equals(object? other) => other is Font value && Equals(value);

   public override int GetHashCode() => Id.GetHashCode();

   public override string ToString() => IsNull ? "Font(null)" : $"Font({Id})";

   public static bool operator ==(Font left, Font right) => left.Equals(right);

   public static bool operator !=(Font left, Font right) => !left.Equals(right);
}

}
