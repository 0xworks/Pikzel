using System;
using System.Runtime.InteropServices;

namespace Pikzel {

// The id of an asset in the project: a mesh, a skeleton, an animation clip or graph. Components
// name assets by id (Animator.Graph, MeshInstance.Mesh), as scene files do, so that renaming or
// moving the asset's file breaks nothing.
//
// It is the engine's Guid (see Core/Guid.h), two 64-bit halves, and crosses to the engine as it is
// (ScriptGuid in ScriptInterop.h). Written as 32 hexadecimal digits, high half first, as scene
// files and the editor write it. Null names no asset.
[StructLayout(LayoutKind.Sequential)]
public readonly struct AssetId : IEquatable<AssetId> {
   public static readonly AssetId Null = default;

   public AssetId(ulong high, ulong low) {
      High = high;
      Low = low;
   }

   public ulong High { get; }
   public ulong Low { get; }

   public bool IsNull => High == 0 && Low == 0;

   // Reads an id as scene files write it, or gives Null if text is not 32 hexadecimal digits.
   public static AssetId Parse(string text) {
      if (text.Length != 32 || !ulong.TryParse(text.AsSpan(0, 16), System.Globalization.NumberStyles.AllowHexSpecifier, null, out ulong high)
         || !ulong.TryParse(text.AsSpan(16), System.Globalization.NumberStyles.AllowHexSpecifier, null, out ulong low)) {
         return Null;
      }
      return new AssetId(high, low);
   }

   public bool Equals(AssetId other) => High == other.High && Low == other.Low;

   public override bool Equals(object? other) => other is AssetId id && Equals(id);

   public override int GetHashCode() => HashCode.Combine(High, Low);

   public override string ToString() => $"{High:x16}{Low:x16}";

   public static bool operator ==(AssetId left, AssetId right) => left.Equals(right);

   public static bool operator !=(AssetId left, AssetId right) => !left.Equals(right);
}

}
