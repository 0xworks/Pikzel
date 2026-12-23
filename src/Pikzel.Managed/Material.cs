using System;

namespace Pikzel {

// A material asset: what a surface looks like, its colour, roughness, glow and the rest. One of a
// model's, or a material file of the project's. For drawing a mesh with (MeshInstance.SetMaterial).
//
// A Material field is chosen in the editor, from the project's materials, and saved with the scene
// as the material's asset id, as a Prefab field is. The materials a script's fields name are loaded
// with the script, so that a mesh given one shows it at once.
public readonly struct Material : IEquatable<Material> {
   public static readonly Material Null = default;

   public Material(AssetId id) {
      Id = id;
   }

   public AssetId Id { get; }

   public bool IsNull => Id.IsNull;

   public bool Equals(Material other) => Id == other.Id;

   public override bool Equals(object? other) => other is Material value && Equals(value);

   public override int GetHashCode() => Id.GetHashCode();

   public override string ToString() => IsNull ? "Material(null)" : $"Material({Id})";

   public static bool operator ==(Material left, Material right) => left.Equals(right);

   public static bool operator !=(Material left, Material right) => !left.Equals(right);
}

}
