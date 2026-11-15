#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"

#include <array>
#include <optional>
#include <string_view>

// Built-in meshes of simple shapes (a box, a sphere, a capsule and so on) for blocking out a
// level, standing in for art that is not made yet, and testing.
//
// They are generated in code rather than imported, so every project has them without any files.
// Each has a fixed AssetId, derived from a constant root id (see GetPrimitiveMeshId), so a scene
// refers to one exactly as it refers to an imported mesh: a MeshInstance holding its id. They are
// handed to the asset manager in memory (AddPrimitiveAssets), so that whatever draws a scene finds
// them by id like any other mesh, and nothing else needs to know they are special.
//
// All of them share one material, a plain light grey dielectric, rather than glTF's default
// material (white, and fully metallic, which looks black without an environment to reflect).
//
// Sizes are those of PrimitiveDimensions, in metres, and every shape is centred on its origin,
// with its axis (if it has one) along Y. The collider made for each shape matches its size (see
// MakePrimitiveCollider).
namespace Pikzel {

enum class PrimitiveShape {
   Box,
   Sphere,
   Capsule,
   Cylinder,
   Cone,
   Torus,
   Plane,
   // A wedge filling the box's bounds: full height along its back (-Z), sloping down to the
   // ground at its front (+Z), so walking forward (-Z) climbs it. A 45 degree slope at its own
   // size; scaling it along Z makes it gentler.
   Ramp,
};

constexpr std::array AllPrimitiveShapes = {
   PrimitiveShape::Box,
   PrimitiveShape::Sphere,
   PrimitiveShape::Capsule,
   PrimitiveShape::Cylinder,
   PrimitiveShape::Cone,
   PrimitiveShape::Torus,
   PrimitiveShape::Plane,
   PrimitiveShape::Ramp,
};

// The size of each primitive. Most fit in a 1 m cube, so that scaling an entity by n makes its
// shape n metres across. The capsule is 2 m tall, roughly a person's height, and the plane is
// 10 m square, a floor to start a level on.
struct PrimitiveDimensions {
   // A box's edges, and the ramp's.
   static constexpr float BoxSize = 1.0f;
   // The radius of the sphere, capsule, cylinder and cone.
   static constexpr float Radius = 0.5f;
   // Whole heights along Y, end to end. The capsule's includes its rounded ends.
   static constexpr float CapsuleHeight = 2.0f;
   static constexpr float CylinderHeight = 1.0f;
   static constexpr float ConeHeight = 1.0f;
   // The torus lies in the XZ plane. Its radius is from its centre to the middle of its tube,
   // so it is (TorusRadius + TorusTubeRadius) * 2 = 1 m across.
   static constexpr float TorusRadius = 0.4f;
   static constexpr float TorusTubeRadius = 0.1f;
   // The plane is in the XZ plane, facing +Y.
   static constexpr float PlaneSize = 10.0f;
};

// For people: "Box", "Sphere" and so on.
std::string_view GetPrimitiveName(PrimitiveShape shape);

// The fixed id of a primitive's mesh, and of the material they all use.
AssetId GetPrimitiveMeshId(PrimitiveShape shape);
AssetId GetPrimitiveMaterialId();

// The name of the primitive mesh or material with this id, or nothing if it is not one. For tools
// that show asset references, which look assets up in the project's asset database, where the
// primitives are not.
std::optional<std::string_view> FindPrimitiveAssetName(AssetId id);

// Generates a primitive's mesh, with normals, texture coordinates and tangents, referring to the
// primitive material. Curved surfaces are smooth shaded; edges where the surface turns sharply
// (a box's edges, the rim of a cylinder) have a vertex on each side, each with its face's normal.
// Texture coordinates wrap around curved surfaces once, and cover each flat face once.
MeshAsset CreatePrimitiveMesh(PrimitiveShape shape);

// The material the primitive meshes use.
MaterialAsset CreatePrimitiveMaterial();

class AssetManager;

// Generates every primitive mesh and the primitive material, and gives them to the asset manager
// (AssetManager::Add), so that loading their ids finds them. Every program that draws scenes
// calls it once, after creating its asset manager.
void AddPrimitiveAssets(AssetManager& assets);

}
