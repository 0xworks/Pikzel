// ModelViewer shaders: draw imported glTF meshes with physically based shading.
//
// This file binds resources and assembles each material from its factors and textures.
// The shading itself (BRDF, lights, ambient light, tone mapping) is in Pbr.slang.
//
// The register spaces must match the pipeline layout in Main.cpp:
//
//   space0  push constants  (b0)                per draw: model and normal matrices
//   space1  descriptor set  (b0, t0-t2, s0)     per frame: camera, exposure, lights, environment
//   space2  descriptor set  (b0, t0-t4, s0)     per material: constants, textures, sampler

import Pbr;

// Must match s_MaxLights in Main.cpp.
static const uint MAX_LIGHTS = 16;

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
   // World space, for the direction from each surface point to the eye.
   float3 cameraPosition;
   // Scales scene radiance (candela per square metre) to display values, before tone
   // mapping. See Main.cpp for how it is derived from an exposure value.
   float exposure;
   uint lightCount;
   // The number of mip levels in the specular environment cube.
   uint specularMipCount;
   Light lights[MAX_LIGHTS];
};

struct MaterialConstants {
   // Linear color, multiplied with the base color texture.
   float4 baseColorFactor;
   // Linear color, multiplied with the emissive texture.
   float3 emissiveFactor;
   // Multiplied with the blue channel of the metallic-roughness texture.
   float metallicFactor;
   // Multiplied with the green channel of the metallic-roughness texture.
   float roughnessFactor;
   // How much the occlusion texture darkens ambient light: 0 not at all, 1 fully.
   float occlusionStrength;
   // Fragments with alpha below this are discarded. 0 for materials that are not cut-outs,
   // which then never discard.
   float alphaCutoff;
   // Scales the normal map's tilt away from the surface normal. 0 for materials without a
   // normal map, which flattens the white placeholder texture to the surface normal.
   float normalScale;
};

[[vk::push_constant]] ConstantBuffer<DrawConstants> g_Draw : register(b0, space0);
ConstantBuffer<FrameConstants> g_Frame : register(b0, space1);
// The environment, prepared for image-based lighting (see EnvironmentMaps in Pbr.slang).
TextureCube g_IrradianceMap : register(t0, space1);
TextureCube g_SpecularMap : register(t1, space1);
Texture2D g_BrdfLookupTable : register(t2, space1);
SamplerState g_EnvironmentSampler : register(s0, space1);
ConstantBuffer<MaterialConstants> g_Material : register(b0, space2);

// Materials without one of these textures get a white texture in its place, so every
// factor is used as it is, without needing a separate code path.
Texture2D g_BaseColor : register(t0, space2);         // sRGB
Texture2D g_MetallicRoughness : register(t1, space2); // linear: roughness in G, metalness in B
Texture2D g_Occlusion : register(t2, space2);         // linear: occlusion in R
Texture2D g_Emissive : register(t3, space2);          // sRGB
Texture2D g_Normal : register(t4, space2);            // linear: tangent-space normal in RGB
SamplerState g_Sampler : register(s0, space2);

struct VertexInput {
   [[vk::location(0)]] float3 position : POSITION;
   [[vk::location(1)]] float3 normal : NORMAL;
   [[vk::location(2)]] float2 uv : TEXCOORD0;
   // xyz along the direction u increases; w (+1 or -1) is the bitangent's sign. Zero for
   // meshes whose material has no normal map.
   [[vk::location(3)]] float4 tangent : TANGENT;
};

struct VertexOutput {
   float4 position : SV_Position;
   float3 worldPosition : POSITION;
   float3 normal : NORMAL;
   float4 tangent : TANGENT;
   float2 uv : TEXCOORD0;
};

// Normalises a vector, leaving a zero vector zero instead of making it NaN.
float3 SafeNormalize(float3 v) {
   return v * rsqrt(max(dot(v, v), 1e-20));
}

[shader("vertex")]
VertexOutput VertexMain(VertexInput input) {
   const float4 worldPosition = mul(float4(input.position, 1.0), g_Draw.model);

   VertexOutput output;
   output.position = mul(worldPosition, g_Frame.viewProjection);
   output.worldPosition = worldPosition.xyz;
   // A non-uniform scale would skew normals transformed by the model matrix itself, so they
   // are transformed by its inverse transpose, which keeps them perpendicular to the surface.
   //
   // Both are normalised here, before interpolation, because scaling affects them in
   // opposite ways: the inverse transpose shrinks normals where the model matrix stretches
   // tangents. MikkTSpace's frames are defined for unit-length vectors.
   output.normal = SafeNormalize(mul(input.normal, g_Draw.normalMatrix).xyz);
   // A tangent lies along the surface, so it transforms like any direction on it: by the
   // model matrix itself (w = 0 leaves out the translation).
   output.tangent.xyz = SafeNormalize(mul(float4(input.tangent.xyz, 0.0), g_Draw.model).xyz);
   // A mirror image reverses the handedness of the frame. The bitangent is rebuilt from a
   // cross product, which does not mirror, so its sign must flip instead.
   output.tangent.w = g_Draw.isMirrored != 0 ? -input.tangent.w : input.tangent.w;
   output.uv = input.uv;
   return output;
}

[shader("fragment")]
float4 FragmentMain(VertexOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target {
   // sRGB textures (and the white placeholder) are decoded to linear values as they are
   // sampled.
   const float4 baseColor = g_Material.baseColorFactor * g_BaseColor.Sample(g_Sampler, input.uv);
   if (baseColor.a < g_Material.alphaCutoff) {
      discard;
   }

   // Double-sided materials are drawn without back-face culling. Seen from behind, the
   // surface faces away from its normal, so the whole tangent frame is flipped to light the
   // back side as a surface in its own right. Negating the normal and tangent leaves their
   // cross product unchanged, so the bitangent's sign is negated too. Single-sided
   // materials only ever show front faces. The rasteriser's idea of front is reversed for
   // mirrored transforms.
   float3 vertexNormal = input.normal;
   float4 tangent = input.tangent;
   const bool isBackFace = isFrontFace == (g_Draw.isMirrored != 0);
   if (isBackFace) {
      vertexNormal = -vertexNormal;
      tangent = -tangent;
   }

   // Normal mapping. The texture stores a normal in tangent space, in which x runs along
   // the tangent, y along the bitangent and z along the surface normal, each mapped from
   // [-1, 1] into [0, 1]. A flat surface is (0.5, 0.5, 1), which is why normal maps look
   // mostly lilac. The tangent-space normal is turned into a world-space one by expressing
   // it in the interpolated frame.
   //
   // This follows MikkTSpace's own recipe, which is what makes the result match the baking
   // tool: the bitangent is rebuilt per pixel from the interpolated normal and tangent, and
   // neither is normalised first. Only the final normal is.
   float3 tangentSpaceNormal = g_Normal.Sample(g_Sampler, input.uv).xyz * 2.0 - 1.0;
   tangentSpaceNormal.xy *= g_Material.normalScale;
   const float3 bitangent = cross(vertexNormal, tangent.xyz) * tangent.w;
   const float3 normal = normalize(tangentSpaceNormal.x * tangent.xyz + tangentSpaceNormal.y * bitangent + tangentSpaceNormal.z * vertexNormal);

   const float4 metallicRoughness = g_MetallicRoughness.Sample(g_Sampler, input.uv);
   Surface surface;
   surface.baseColor = baseColor.rgb;
   surface.metallic = saturate(g_Material.metallicFactor * metallicRoughness.b);
   surface.roughness = saturate(g_Material.roughnessFactor * metallicRoughness.g);
   surface.normal = normal;

   const float occlusion = lerp(1.0, g_Occlusion.Sample(g_Sampler, input.uv).r, g_Material.occlusionStrength);

   const float3 v = normalize(g_Frame.cameraPosition - input.worldPosition);

   EnvironmentMaps environment;
   environment.irradiance = g_IrradianceMap;
   environment.specular = g_SpecularMap;
   environment.specularMipCount = g_Frame.specularMipCount;
   environment.brdfLookupTable = g_BrdfLookupTable;
   environment.linearSampler = g_EnvironmentSampler;

   float3 radiance = ShadeEnvironment(surface, v, environment, occlusion);
   for (uint i = 0; i < min(g_Frame.lightCount, MAX_LIGHTS); ++i) {
      radiance += ShadeLight(surface, input.worldPosition, v, g_Frame.lights[i]);
   }

   // glTF gives emission no physical unit, so it cannot be exposed like reflected light. It
   // is added after exposure instead, relative to display white: an emissive factor of 1
   // shows as full brightness however bright or dark the scene is.
   const float3 emission = g_Material.emissiveFactor * g_Emissive.Sample(g_Sampler, input.uv).rgb;
   const float3 color = radiance * g_Frame.exposure + emission;

   // The back buffer is sRGB, so the GPU encodes the tone-mapped linear value as it is
   // written. Alpha only matters for blended materials; the opaque pipelines ignore it.
   return float4(ToneMapPbrNeutral(color), baseColor.a);
}
