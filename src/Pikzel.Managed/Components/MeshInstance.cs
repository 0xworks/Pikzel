using Pikzel.Interop;

namespace Pikzel {

// What gameplay does with a MeshInstance: change what it is drawn with.
//
// A mesh has a material for each of its parts (submeshes), numbered from 0 as the properties panel
// lists them. An instance can draw any of them with another material instead, which changes only
// that entity: a lamp that turns red, a crate that is highlighted.
//
//    public Material Alarm;
//    ...
//    _lamp.Get<MeshInstance>().SetMaterial(0, Alarm);
//    _lamp.Get<MeshInstance>().SetMaterial(0, Material.Null);   // the mesh's own again
//
// Name the materials in the script's fields, as here, and they are loaded before they are wanted.
// The mesh is not drawn while a material of its own is loading, so one reached any other way (made
// from an AssetId) makes it vanish for a few frames the first time.
//
// This swaps whole materials. The materials themselves are shared by everything drawn with them,
// and a script cannot change them.
public readonly partial struct MeshInstance {
   // Material.Null gives the part back to the mesh's own material.
   public unsafe void SetMaterial(int submesh, Material material) {
      AssetId id = material.Id;
      Bootstrap.Native.SetMeshMaterial(ScriptRuntime.RequireContext(), Entity.Handle, submesh, &id);
   }

   // The material given to the part in place of the mesh's own, or Material.Null if none is.
   public unsafe Material GetMaterial(int submesh) {
      AssetId id = AssetId.Null;
      Bootstrap.Native.GetMeshMaterial(ScriptRuntime.RequireContext(), Entity.Handle, submesh, &id);
      return new Material(id);
   }
}

}
