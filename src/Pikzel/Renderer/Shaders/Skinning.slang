// Skins one mesh instance: moves each vertex of the mesh with the joints it is bound to, and
// writes the result where the draws that follow read their vertices.
//
// A skinned vertex is the weighted sum of where each of its joints takes it. Each joint's
// matrix (inverse bind x joint's current transform) takes the mesh's space, in which the
// vertices were modelled, to the skeleton's model space: the space of the entity the skeleton
// hangs from (Animator::SkeletonEntity), which the draws place in the world. Joint matrices are blended before they are applied, so
// a vertex is transformed once rather than once per joint.
//
// Normals and tangents are transformed by the blended matrix's linear part and normalised.
// That is exact for rotations and uniform scales, which is what skeletons use. A non-uniform
// scale on a joint would want the inverse transpose, as Model.slang uses for whole meshes.
//
// Every buffer is a structured buffer of structs made only of scalars and float4s, which
// Vulkan's and D3D12's structured buffer rules lay out identically, with no padding. The
// layouts must match SceneRenderer.cpp (SkinnedVertexLayout, JointMatrix,
// SkinningConstants) and SkinVertex in Asset/ModelData.h.
//
// Everything is bound directly to the pipeline (root descriptors and push constants), none
// of it through descriptor sets, since it changes with every mesh skinned:
//
//   space0  push constants     (b0)   the vertex count and where this mesh's data starts
//           root descriptors   (t0)   the mesh's vertices, as MeshVertex
//                              (t1)   the mesh's joints and weights, as SkinVertex
//                              (t2)   the frame's joint matrices, for every skinned mesh
//                              (u0)   the frame's skinned vertices, for every skinned mesh

// MeshVertex: position, normal, uv, tangent, as 12 floats.
struct Vertex {
   float positionX, positionY, positionZ;
   float normalX, normalY, normalZ;
   float u, v;
   float tangentX, tangentY, tangentZ, tangentW;
};

// SkinVertex: four 16-bit joint indices, two to a uint, then four weights.
struct SkinVertex {
   uint joints01;
   uint joints23;
   float weight0, weight1, weight2, weight3;
};

// An affine transform, stored transposed: each row gives one component of the result. For a
// point p, the result's x is dot(x, float4(p, 1)), and so on. Three rows rather than the
// four of the row-vector matrix the CPU uses, since the fourth column of that matrix is
// always (0, 0, 0, 1).
struct JointMatrix {
   float4 x;
   float4 y;
   float4 z;
};

struct SkinningConstants {
   uint vertexCount;
   // Where the mesh's joint matrices start in g_JointMatrices.
   uint firstJoint;
   // Where the mesh's skinned vertices start in g_SkinnedVertices.
   uint firstSkinnedVertex;
   uint padding;
};

[[vk::push_constant]] ConstantBuffer<SkinningConstants> g_Skinning : register(b0, space0);
StructuredBuffer<Vertex> g_Vertices : register(t0, space0);
StructuredBuffer<SkinVertex> g_SkinVertices : register(t1, space0);
StructuredBuffer<JointMatrix> g_JointMatrices : register(t2, space0);
RWStructuredBuffer<Vertex> g_SkinnedVertices : register(u0, space0);

JointMatrix Scale(const JointMatrix m, const float weight) {
   JointMatrix result;
   result.x = m.x * weight;
   result.y = m.y * weight;
   result.z = m.z * weight;
   return result;
}

JointMatrix Add(const JointMatrix a, const JointMatrix b) {
   JointMatrix result;
   result.x = a.x + b.x;
   result.y = a.y + b.y;
   result.z = a.z + b.z;
   return result;
}

float3 TransformPoint(const JointMatrix m, const float3 p) {
   const float4 point = float4(p, 1.0);
   return float3(dot(m.x, point), dot(m.y, point), dot(m.z, point));
}

float3 TransformDirection(const JointMatrix m, const float3 d) {
   return float3(dot(m.x.xyz, d), dot(m.y.xyz, d), dot(m.z.xyz, d));
}

// A zero vector stays zero (tangents are zero for meshes without a normal map) rather than
// becoming NaN.
float3 SafeNormalize(const float3 v) {
   const float lengthSquared = dot(v, v);
   return lengthSquared > 0.0 ? v * rsqrt(lengthSquared) : v;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void ComputeMain(uint3 id : SV_DispatchThreadID) {
   const uint index = id.x;
   if (index >= g_Skinning.vertexCount) {
      return;
   }

   // The importer makes every skinned vertex's weights sum to 1, so the blend needs no
   // normalising.
   const SkinVertex skin = g_SkinVertices[index];
   const uint first = g_Skinning.firstJoint;
   JointMatrix m = Scale(g_JointMatrices[first + (skin.joints01 & 0xFFFF)], skin.weight0);
   m = Add(m, Scale(g_JointMatrices[first + (skin.joints01 >> 16)], skin.weight1));
   m = Add(m, Scale(g_JointMatrices[first + (skin.joints23 & 0xFFFF)], skin.weight2));
   m = Add(m, Scale(g_JointMatrices[first + (skin.joints23 >> 16)], skin.weight3));

   const Vertex source = g_Vertices[index];
   const float3 position = TransformPoint(m, float3(source.positionX, source.positionY, source.positionZ));
   const float3 normal = SafeNormalize(TransformDirection(m, float3(source.normalX, source.normalY, source.normalZ)));
   const float3 tangent = SafeNormalize(TransformDirection(m, float3(source.tangentX, source.tangentY, source.tangentZ)));

   Vertex result;
   result.positionX = position.x;
   result.positionY = position.y;
   result.positionZ = position.z;
   result.normalX = normal.x;
   result.normalY = normal.y;
   result.normalZ = normal.z;
   result.u = source.u;
   result.v = source.v;
   result.tangentX = tangent.x;
   result.tangentY = tangent.y;
   result.tangentZ = tangent.z;
   result.tangentW = source.tangentW;
   g_SkinnedVertices[g_Skinning.firstSkinnedVertex + index] = result;
}
