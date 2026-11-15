#include "Pikzel/Scene/PrimitiveInstantiation.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/vector4f.h>

#include <string>

namespace Pikzel {

Collider MakePrimitiveCollider(const PrimitiveShape shape) {
   using Size = PrimitiveDimensions;
   switch (shape) {
      case PrimitiveShape::Box:
         return {.HalfExtents = rtm::vector_set(0.5f * Size::BoxSize), .Shape = ColliderShape::Box};
      case PrimitiveShape::Sphere:
         return {.Shape = ColliderShape::Sphere, .Radius = Size::Radius};
      case PrimitiveShape::Capsule:
         return {.Shape = ColliderShape::Capsule, .Radius = Size::Radius, .Height = Size::CapsuleHeight};
      case PrimitiveShape::Cylinder:
         return {.Shape = ColliderShape::Cylinder, .Radius = Size::Radius, .Height = Size::CylinderHeight};
      case PrimitiveShape::Cone:
         return {.Shape = ColliderShape::Cone, .Radius = Size::Radius, .Height = Size::ConeHeight};
      case PrimitiveShape::Torus:
         return {.Shape = ColliderShape::Torus, .Radius = Size::TorusRadius, .TubeRadius = Size::TorusTubeRadius};
      case PrimitiveShape::Ramp:
         return {.HalfExtents = rtm::vector_set(0.5f * Size::BoxSize), .Shape = ColliderShape::Ramp};
      case PrimitiveShape::Plane: {
         constexpr float halfThickness = 0.05f;
         return {.Center = rtm::vector_set(0.0f, -halfThickness, 0.0f), .HalfExtents = rtm::vector_set(0.5f * Size::PlaneSize, halfThickness, 0.5f * Size::PlaneSize), .Shape = ColliderShape::Box};
      }
   }
   return {};
}


Entity InstantiatePrimitive(Scene& scene, const PrimitiveShape shape, const Entity parent) {
   const Entity entity = scene.CreateEntity(std::string(GetPrimitiveName(shape)), parent);
   scene.Add<MeshInstance>(entity, MeshInstance{.Mesh = GetPrimitiveMeshId(shape)});
   scene.Add<Collider>(entity, MakePrimitiveCollider(shape));
   return entity;
}

}
