// ModelViewer shaders: draw imported glTF meshes with their base color, lit by one
// directional light.
//
// This is not yet physically based shading. Materials carry everything a metallic-roughness
// BRDF needs (see Asset/ModelData.h), but only the base color is used here, with simple
// Lambertian lighting. That is enough to check that geometry, transforms, texture
// coordinates, color spaces and alpha modes are imported correctly.
//
// The register spaces must match the pipeline layout in Main.cpp:
//
//   space0  push constants  (b0)          per draw: model and normal matrices
//   space1  descriptor set  (b0)          per frame: camera and light
//   space2  descriptor set  (b0, t0, s0)  per material: constants, base color texture, sampler

struct DrawConstants {
   float4x4 model;
   // The inverse transpose of the model matrix's 3x3 part, for transforming normals. A
   // float3x4 rather than a float3x3: see Float3x4 in Renderer/ShaderTypes.h.
   float3x4 normalMatrix;
   // Non-zero when the model matrix is a mirror image (negative determinant). Mirroring
   // reverses the winding of every triangle, so the rasteriser sees front faces as back
   // faces and the other way round.
   uint isMirrored;
};

struct FrameConstants {
   float4x4 viewProjection;
   // Points towards the light, in world space. Normalised.
   float3 directionToLight;
   // Fraction of the base color lit even when facing away from the light.
   float ambient;
};

struct MaterialConstants {
   // Linear color, multiplied with the base color texture.
   float4 baseColorFactor;
   // Fragments with alpha below this are discarded. 0 for materials that are not cut-outs,
   // which then never discard.
   float alphaCutoff;
};

[[vk::push_constant]] ConstantBuffer<DrawConstants> g_Draw : register(b0, space0);
ConstantBuffer<FrameConstants> g_Frame : register(b0, space1);
ConstantBuffer<MaterialConstants> g_Material : register(b0, space2);
Texture2D g_BaseColor : register(t0, space2);
SamplerState g_Sampler : register(s0, space2);

struct VertexInput {
   [[vk::location(0)]] float3 position : POSITION;
   [[vk::location(1)]] float3 normal : NORMAL;
   [[vk::location(2)]] float2 uv : TEXCOORD0;
};

struct VertexOutput {
   float4 position : SV_Position;
   float3 normal : NORMAL;
   float2 uv : TEXCOORD0;
};

[shader("vertex")]
VertexOutput VertexMain(VertexInput input) {
   const float4 worldPosition = mul(float4(input.position, 1.0), g_Draw.model);

   VertexOutput output;
   output.position = mul(worldPosition, g_Frame.viewProjection);
   // A non-uniform scale would skew normals transformed by the model matrix itself, so they
   // are transformed by its inverse transpose, which keeps them perpendicular to the surface.
   output.normal = mul(input.normal, g_Draw.normalMatrix).xyz;
   output.uv = input.uv;
   return output;
}

[shader("fragment")]
float4 FragmentMain(VertexOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target {
   // The texture is sRGB (or a white placeholder), so the sample is already linear.
   const float4 baseColor = g_Material.baseColorFactor * g_BaseColor.Sample(g_Sampler, input.uv);
   if (baseColor.a < g_Material.alphaCutoff) {
      discard;
   }

   // Double-sided materials are drawn without back-face culling. Seen from behind, the
   // surface faces away from its normal, so the normal is flipped to light the back side
   // as a surface in its own right. Single-sided materials only ever show front faces.
   // The rasteriser's idea of front is reversed for mirrored transforms.
   float3 normal = normalize(input.normal);
   const bool isBackFace = isFrontFace == (g_Draw.isMirrored != 0);
   if (isBackFace) {
      normal = -normal;
   }

   const float diffuse = saturate(dot(normal, g_Frame.directionToLight));
   const float lighting = g_Frame.ambient + (1.0 - g_Frame.ambient) * diffuse;

   // Alpha only matters for blended materials; the opaque pipelines ignore it.
   return float4(baseColor.rgb * lighting, baseColor.a);
}
