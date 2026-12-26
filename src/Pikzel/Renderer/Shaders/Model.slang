// Scene renderer shaders: draw meshes with physically based shading.
//
// This file binds resources and assembles each material from its factors and textures.
// The shading itself (BRDF, lights, ambient light) is in Pbr.slang.
//
// The register spaces must match the pipeline layouts in SceneRenderer.cpp:
//
//   space0  push constants  (b0)                  per draw: model and normal matrices
//   space1  descriptor set  (b0, t0-t10, s0-s2)   per frame: camera, exposure, environment, shadow maps, scene colour, ambient occlusion, lights
//   space2  descriptor set  (b0, t0-t16, s0)      per material: constants, textures, sampler
//
// The shadow pass (ShadowVertexMain, ShadowFragmentMain) renders each shadow map with
// the same push constants and material set, but its frame set holds only b1, the cascade's
// ShadowPassConstants: it renders into the shadow map, so it must not also have it bound
// for reading.
//
// The entity id pass (ShadowVertexMain again, with PickFragmentMain) renders the id of the
// entity at each pixel, for picking in the editor. It has the shadow pass's layout, with the
// camera's view-projection in place of a light's.

import GridPattern;
import Pbr;

// The grid the view is divided into to find each pixel's lights. Must match LightClusters.h, which
// explains it.
static const uint LIGHT_CLUSTER_COLUMNS = 16;
static const uint LIGHT_CLUSTER_ROWS = 9;
static const uint LIGHT_CLUSTER_SLICES = 24;

// The number of lights in a cluster that the light cluster view shows in full red.
static const float LIGHT_CLUSTER_VIEW_MAX = 16.0;

// Must match s_NoShadow in GpuLight.h: no shadow-casting light, or a light without a shadow
// map.
static const uint NO_SHADOW = 0xFFFFFFFF;

// Must match s_MaxSpotShadows in SceneRenderer.cpp. Per-light values are packed in float4s.
static const uint MAX_SPOT_SHADOWS = 4;

// Must match s_CascadeCount in SceneRenderer.cpp. Per-cascade values are packed in float4s, so at
// most 4.
static const uint CASCADE_COUNT = 4;

struct DrawConstants {
   float4x4 model;
   // The inverse transpose of the model matrix's 3x3 part, for transforming normals. A
   // float3x4 rather than a float3x3: see Float3x4 in Renderer/ShaderTypes.h.
   float3x4 normalMatrix;
   // Non-zero when the model matrix is a mirror image (negative determinant). Mirroring
   // reverses the winding of every triangle, so the rasteriser sees front faces as back
   // faces and the other way round.
   uint isMirrored;
   // Which entity the mesh belongs to, for the entity id pass: its handle plus one, so that 0
   // can mean "no entity". Unused by the other passes.
   uint entityId;
   // Non-zero for surfaces drawn after the opaque scene, blended or transmissive. They do not
   // read the screen-space ambient occlusion, which describes the opaque surface behind them.
   uint isTransparent;
};

struct FrameConstants {
   float4x4 viewProjection;
   // Take world space to each shadow cascade's clip space, which its shadow map covers.
   float4x4 cascadeViewProjections[CASCADE_COUNT];
   // Where each cascade ends, as a distance from the camera along cameraForward. A point
   // uses the first cascade that ends beyond it.
   float4 cascadeEnds;
   // How far, in world units, a surface point is moved along its normal before it is looked
   // up in each cascade: about one of that cascade's texels. See SampleShadow.
   float4 cascadeNormalOffsets;
   // Take world space to each shadowed spot light's clip space, indexed by its shadowIndex.
   float4x4 spotShadowViewProjections[MAX_SPOT_SHADOWS];
   // The width of a spot light's shadow map texel at distance 1 from the light, for the
   // normal offset. See SampleSpotShadow.
   float4 spotShadowTexelScales;
   // World space, for the direction from each surface point to the eye.
   float3 cameraPosition;
   // Scales scene radiance (candela per square metre) to display values, before tone
   // mapping. See Exposure.h for how it is derived from an exposure value.
   float exposure;
   // The unit direction the camera looks in, for each point's distance into the view.
   float3 cameraForward;
   // How many lights reach everywhere: the first of g_Lights, which every pixel uses. The rest are
   // listed in the clusters they reach.
   uint unboundedLightCount;
   // The number of mip levels in the specular environment cube.
   uint specularMipCount;
   // The directional light that casts shadows from the cascades, an index into g_Lights, or
   // NO_SHADOW. Spot and point lights say whether they have shadows with their shadowIndex.
   uint shadowLightIndex;
   // Non-zero to tint each cascade a different colour (--show-cascades).
   uint isCascadeViewEnabled;
   // The near plane distance the point light shadow cubes were rendered with.
   float pointShadowNear;
   // Turns a world direction into the environment's own, for looking it up (see
   // EnvironmentMaps in Pbr.slang).
   float3x4 worldToEnvironment;
   // Scales the environment maps' values to luminance.
   float environmentIntensity;
   // Non-zero when the view is multisampled, and cut-out materials are drawn with alpha to
   // coverage rather than discarding their holes (see CoverageAlpha).
   uint isAlphaToCoverageEnabled;
   // Non-zero when g_AmbientOcclusion holds this view's ambient occlusion, which opaque
   // surfaces combine with their material's (see FragmentMain).
   uint isAmbientOcclusionEnabled;
   // How strongly it darkens: 0 not at all, 1 as computed.
   float ambientOcclusionStrength;
   // Non-zero for the wider of FilterShadowMap's two filters.
   uint isShadowFilterWide;
   // The distances from the camera, along cameraForward, between which the cascades' shadows fade
   // out. Beyond any point if they reach across the whole scene.
   float shadowFadeStart;
   float shadowFadeEnd;
   // Non-zero to show how many lights each cluster lists (--show-light-clusters).
   uint isLightClusterViewEnabled;
   // Clusters per pixel across and down the image.
   float2 lightClusterScale;
   // Turn the logarithm of a point's distance into the view into its slice of clusters.
   float lightClusterSliceScale;
   float lightClusterSliceBias;
};

// Must match LightCluster in LightClusters.h: which part of g_LightIndices is one cluster's.
struct LightCluster {
   uint firstIndex;
   uint lightCount;
};

// OpenPBR's parameters (see Surface in Pbr.slang), each multiplied with its texture where it
// has one. Must match MaterialConstants in GpuAssets.cpp.
struct MaterialConstants {
   // Linear color, multiplied with the base color texture's RGB.
   float3 baseColor;
   float baseWeight;
   // Linear color, multiplied with the specular color texture.
   float3 specularColor;
   // Multiplied with the blue channel of the metalness-roughness texture.
   float baseMetalness;
   // emission_color times emission_luminance, in nits. Multiplied with the emission color
   // texture.
   float3 emission;
   float baseDiffuseRoughness;
   // Multiplied with the alpha channel of the specular weight texture.
   float specularWeight;
   // Multiplied with the green channel of the metalness-roughness texture.
   float specularRoughness;
   float specularIor;
   // Multiplied with the base color texture's alpha.
   float geometryOpacity;
   // How much the occlusion texture darkens ambient light: 0 not at all, 1 fully.
   float occlusionStrength;
   // Fragments with opacity below this are discarded. 0 for materials that are not cut-outs,
   // which then never discard.
   float alphaCutoff;
   // Scales the normal map's tilt away from the surface normal. 0 for materials without a
   // normal map, which makes the flat placeholder texture decode to exactly the surface
   // normal (8-bit 0.5 is not quite 0.5).
   float normalScale;
   // Which optional parts of the model the material uses: MATERIAL_FEATURE_* bits (see
   // Pbr.slang), plus MATERIAL_FEATURE_ANISOTROPY_TEXTURE.
   uint features;
   // The coat. Its weight and roughness are multiplied with the red and green channels of
   // their textures.
   float3 coatColor;
   float coatWeight;
   // The fuzz. Its color is multiplied with the fuzz color texture's RGB.
   float3 fuzzColor;
   float fuzzWeight;
   // Multiplied with the green channel of the coat roughness texture.
   float coatRoughness;
   float coatIor;
   float coatDarkening;
   // As normalScale, for the coat's normal map.
   float coatNormalScale;
   // Multiplied with the alpha channel of the fuzz roughness texture.
   float fuzzRoughness;
   // Multiplied with the blue channel of the anisotropy texture.
   float specularRoughnessAnisotropy;
   // The cosine and sine of the angle the tangent is turned by, about the normal, from the
   // mesh's tangent towards its bitangent.
   float2 tangentRotation;
   // Multiplied with the red channel of the thin film weight texture.
   float thinFilmWeight;
   // In micrometres. With a thickness texture, its green channel maps 0 to 1 onto
   // thinFilmThicknessMin to thinFilmThickness.
   float thinFilmThickness;
   float thinFilmThicknessMin;
   float thinFilmIor;
   // The transmission. Its weight is multiplied with the red channel of its texture. The depth is
   // in metres, and 0 for a thin-walled surface, whose color is a tint.
   float3 transmissionColor;
   float transmissionWeight;
   float transmissionDepth;
   // In metres in the mesh's own space, multiplied with the green channel of its texture. 0 for a
   // thin-walled surface.
   float transmissionThickness;
   // The grid pattern (MATERIAL_FEATURE_GRID; see GridPattern in GridPattern.slang). The cell
   // size is in metres, and the line widths are fractions of their cells.
   float gridCellSize;
   float gridSubdivisions;
   float3 gridLineColor;
   float gridLineWidth;
   float3 gridFloorColor;
   float gridSecondaryLineWidth;
   float3 gridWallColor;
   float gridSecondaryStrength;
   float gridCheckerStrength;
   float gridBlendSharpness;
   // GRID_SPACE_WORLD or GRID_SPACE_OBJECT.
   uint gridSpace;
   float padding;
};

// The material has an anisotropy texture, whose direction replaces the tangent's. A white
// placeholder would read as a direction of (1, 1), so without one the shader must not read
// it. Must match MaterialFeature in GpuAssets.h.
static const uint MATERIAL_FEATURE_ANISOTROPY_TEXTURE = 16;
// The material draws a procedural grid over its base color. Must match MaterialFeature in
// GpuAssets.h.
static const uint MATERIAL_FEATURE_GRID = 64;
// The textures few materials have, read only by those that do. Must match MaterialFeature in
// GpuAssets.h, which says more about packed occlusion.
static const uint MATERIAL_FEATURE_EMISSION_TEXTURE = 128;
static const uint MATERIAL_FEATURE_SPECULAR_WEIGHT_TEXTURE = 256;
static const uint MATERIAL_FEATURE_SPECULAR_COLOR_TEXTURE = 512;
static const uint MATERIAL_FEATURE_OCCLUSION_TEXTURE = 1024;
static const uint MATERIAL_FEATURE_PACKED_OCCLUSION = 2048;

// Must match GridSpace in AssetTypes.h.
static const uint GRID_SPACE_WORLD = 0;
static const uint GRID_SPACE_OBJECT = 1;

[[vk::push_constant]] ConstantBuffer<DrawConstants> g_Draw : register(b0, space0);
ConstantBuffer<FrameConstants> g_Frame : register(b0, space1);
// The environment, prepared for image-based lighting (see EnvironmentMaps in Pbr.slang).
TextureCube g_IrradianceMap : register(t0, space1);
TextureCube g_SpecularMap : register(t1, space1);
Texture2D g_BrdfLookupTable : register(t2, space1);
SamplerState g_EnvironmentSampler : register(s0, space1);
// Depth from the shadow-casting light, one layer per cascade, with a comparison sampler
// (see SampleShadow).
Texture2DArray g_ShadowMap : register(t3, space1);
// Spot lights' shadow maps, one layer each, and point lights' shadow cubes, one cube each,
// indexed by the light's shadowIndex.
Texture2DArray g_SpotShadowMaps : register(t4, space1);
TextureCubeArray g_PointShadowMaps : register(t5, space1);
SamplerComparisonState g_ShadowSampler : register(s1, space1);
// The opaque scene and skybox as they were before blended surfaces were drawn, in exposed
// values, full size in mip 0 and blurrier in each level after, with a trilinear, clamped
// sampler: what a transmissive surface sees behind it (see "Scene colour" in
// docs/SceneRenderer.md). Only surfaces drawn after the copy, blended or transmissive, may read it. During the opaque pass it is
// bound but holds nothing meaningful, since it is copied after that pass.
Texture2D g_SceneColor : register(t6, space1);
SamplerState g_SceneColorSampler : register(s2, space1);
// How much of the environment each pixel of the opaque scene can see, from the depth prepass
// (see Gtao.slang). The same size as the target, single-sampled whatever the view's samples.
Texture2D<float> g_AmbientOcclusion : register(t7, space1);
// The view's lights, the lists of those that reach each cluster, and all the clusters' lists, one
// after another: indices into g_Lights.
StructuredBuffer<Light> g_Lights : register(t8, space1);
StructuredBuffer<LightCluster> g_LightClusters : register(t9, space1);
StructuredBuffer<uint> g_LightIndices : register(t10, space1);
ConstantBuffer<MaterialConstants> g_Material : register(b0, space2);

// Materials without one of these textures get a white texture in its place, so every
// factor is used as it is, without needing a separate code path. The normal map is the
// exception: its placeholder is a flat normal, (0.5, 0.5, 1).
Texture2D g_BaseColor : register(t0, space2);          // sRGB: base color in RGB, opacity in A (alpha is linear even in sRGB formats)
Texture2D g_MetalnessRoughness : register(t1, space2); // linear: roughness in G, metalness in B
Texture2D g_Occlusion : register(t2, space2);          // linear: occlusion in R
Texture2D g_EmissionColor : register(t3, space2);      // sRGB
Texture2D g_Normal : register(t4, space2);             // linear: tangent-space normal, x and y in RG
Texture2D g_SpecularWeight : register(t5, space2);     // specular weight in A
Texture2D g_SpecularColor : register(t6, space2);      // sRGB: specular color in RGB
// The optional layers' textures, read only by materials that use the layer (see features).
// Their channels follow the glTF extensions they come from, so that one image can hold
// several: the coat's weight and roughness in R and G, the fuzz's color and roughness in RGB
// and A, the thin film's weight and thickness in R and G, the transmission's weight in R and the
// thickness in G.
Texture2D g_CoatWeight : register(t7, space2);         // linear: coat weight in R
Texture2D g_CoatRoughness : register(t8, space2);      // linear: coat roughness in G
Texture2D g_CoatNormal : register(t9, space2);         // linear: tangent-space normal, as g_Normal
Texture2D g_FuzzColor : register(t10, space2);         // sRGB: fuzz color in RGB
Texture2D g_FuzzRoughness : register(t11, space2);     // fuzz roughness in A
Texture2D g_Anisotropy : register(t12, space2);        // linear: direction in RG ([-1, 1] as [0, 1]), strength in B
Texture2D g_ThinFilmWeight : register(t13, space2);    // linear: thin film weight in R
Texture2D g_ThinFilmThickness : register(t14, space2); // linear: thin film thickness in G
Texture2D g_TransmissionWeight : register(t15, space2);    // linear: transmission weight in R
Texture2D g_TransmissionThickness : register(t16, space2); // linear: thickness in G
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
   // The position in the mesh's own space, scaled by the model matrix's scale but not turned or
   // moved, for a grid pattern fixed to the object whose cells stay a set size in metres.
   float3 objectPosition : TEXCOORD1;
};

// Normalises a vector, leaving a zero vector zero instead of making it NaN.
float3 SafeNormalize(float3 v) {
   return v * rsqrt(max(dot(v, v), 1e-20));
}

// Turns a normal map's texel into a world-space normal, in the frame of the interpolated vertex
// normal, tangent and bitangent (see FragmentMain).
//
// Only x and y are read from the texture; z is rebuilt from them. A tangent-space normal has
// unit length and always points out of the surface (z >= 0), so z = sqrt(1 - x^2 - y^2)
// carries no extra information. Two-channel normal maps (BC5, as DDS assets usually store
// them) rely on this: they spend all their bits on x and y, and sample as z = 0. Rebuilding z
// for every normal map, rather than only for two-channel ones, keeps one code path, and for
// three-channel maps differs only where the stored normal is not unit length, as in heavily
// filtered mip levels, which it then makes slightly flatter.
//
// A mesh without texture coordinates has no tangents (they are zero), so a normal map has no
// frame to be expressed in and is ignored. Without this, the result would be z times the
// vertex normal, and z is 0 wherever a texel's x and y reach unit length: normalising zero
// gives NaN.
float3 DecodeNormalMap(float2 texel, float scale, float3 vertexNormal, float3 tangent, float3 bitangent) {
   if (dot(tangent, tangent) < 1e-12) {
      return normalize(vertexNormal);
   }
   float3 tangentSpaceNormal;
   tangentSpaceNormal.xy = texel * 2.0 - 1.0;
   tangentSpaceNormal.z = sqrt(saturate(1.0 - dot(tangentSpaceNormal.xy, tangentSpaceNormal.xy)));
   tangentSpaceNormal.xy *= scale;
   return normalize(tangentSpaceNormal.x * tangent + tangentSpaceNormal.y * bitangent + tangentSpaceNormal.z * vertexNormal);
}

// Whether the material has one of the textures few materials have: one of the
// MATERIAL_FEATURE_*_TEXTURE bits, or MATERIAL_FEATURE_PACKED_OCCLUSION.
bool HasTexture(uint feature) {
   return (g_Material.features & feature) != 0;
}

// Any unit vector perpendicular to n, for a mesh that has no tangents. Anisotropy then has an
// arbitrary direction, but the material still renders.
float3 GetAnyTangent(float3 n) {
   const float3 axis = abs(n.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
   return normalize(cross(axis, n));
}

// ------------------------------------------------------------------------------------
// Shadows
// ------------------------------------------------------------------------------------
//
// A shadow map is the scene's depth as seen from the light. A point is lit if nothing lies
// between it and the light: if, moved into the light's clip space, it is at least as near
// to the light as the depth the shadow map holds there. Under reversed-Z, nearer is
// greater, so the comparison is "point >= map".
//
// Two things go wrong with the bare comparison:
//
//  - Shadow acne. Each shadow map texel holds one depth for a patch of surface. Seen from
//    the eye, part of that patch lies behind the stored depth and shadows itself, in
//    stripes. The fix is to bias the comparison in the point's favour. The shadow pipelines
//    push the depths they write away from the light, more for surfaces at a steep angle to
//    it (see DepthBias in Pipeline.h), and SampleShadow moves the point out along its
//    normal before looking it up ("normal offset", Holbein 2011). The two complement each
//    other. At grazing angles a texel covers a long run of depth, and a depth bias large
//    enough to remove acne there also detaches shadows from their casters ("peter
//    panning"); a sideways move of about one texel does not.
//  - Aliasing. One texel lights or shadows a whole block of pixels, so shadow edges are
//    stair-stepped. Percentage-closer filtering (PCF, Reeves et al. 1987) compares the
//    point with several nearby texels and averages the results (not the depths, which
//    would give a depth belonging to neither surface across an edge). The comparison
//    sampler already does this for the 2x2 texels around each lookup, blended
//    bilinearly; SampleShadow adds a 3x3 grid of such lookups, which softens edges over
//    about four texels.
//
// The light's view is split into cascades (see Renderer/ShadowCascades.h): one shadow map
// for each range of distance from the camera, the nearer ones covering less of the scene
// with finer texels. Each point is looked up in the cascade for its distance.
//
// Where one cascade hands over to the next, the texel size jumps several times over, and
// with it the softness and stair-stepping of any shadow edge crossing the boundary. The
// boundary also moves with the camera, so the jump slides across the scene. To hide it,
// the last part of each cascade's range is a band in which the point is looked up in both
// that cascade and the next, and the results fade from one to the other. Only points in
// a band pay for the second lookup.

// The fraction of each cascade's range, at its far end, over which it fades into the next.
static const float CASCADE_BLEND_FRACTION = 0.1;

// The largest finite value a 16-bit float holds: the ceiling for anything written to the HDR
// image (see FragmentMain).
static const float HALF_MAX = 65504.0;

// Which cascade a point is looked up in, and how far it has faded into the next one.
struct CascadeChoice {
   // The first cascade that ends beyond the point's distance into the view.
   uint cascade;
   // How much of the next cascade to use: 0 outside the blend band, rising to 1 at the
   // cascade's end. Always 0 in the last cascade, which has nothing to fade into.
   float blend;
   // How far shadows have faded out altogether: 0 near the camera, 1 where they no longer reach.
   float fade;
};

CascadeChoice SelectCascade(float3 worldPosition) {
   const float distance = dot(worldPosition - g_Frame.cameraPosition, g_Frame.cameraForward);
   CascadeChoice choice;
   choice.cascade = 0;
   choice.fade = saturate((distance - g_Frame.shadowFadeStart) / (g_Frame.shadowFadeEnd - g_Frame.shadowFadeStart));
   [unroll]
   for (uint i = 0; i < CASCADE_COUNT - 1; ++i) {
      if (distance > g_Frame.cascadeEnds[i]) {
         choice.cascade = i + 1;
      }
   }

   choice.blend = 0.0;
   if (choice.cascade < CASCADE_COUNT - 1) {
      const float cascadeStart = choice.cascade > 0 ? g_Frame.cascadeEnds[choice.cascade - 1] : 0.0;
      const float cascadeEnd = g_Frame.cascadeEnds[choice.cascade];
      const float bandStart = cascadeEnd - CASCADE_BLEND_FRACTION * (cascadeEnd - cascadeStart);
      choice.blend = saturate((distance - bandStart) / (cascadeEnd - bandStart));
   }
   return choice;
}

// Percentage-closer filtering of one layer of a shadow map array: a 3x3 grid of comparison
// lookups, one texel apart, each itself blending the 2x2 texels around it. The third
// texture coordinate picks the layer; filtering stays within it. Returns the fraction lit.
//
// The narrow filter, for slower GPUs, is a 2x2 grid instead: less than half the lookups, for
// edges softened over about three texels rather than four.
float FilterShadowMap(Texture2DArray map, float2 uv, uint layer, float depth) {
   float width, height, layerCount;
   map.GetDimensions(width, height, layerCount);
   const float2 texelSize = 1.0 / float2(width, height);
   float sum = 0.0;
   if (g_Frame.isShadowFilterWide == 0) {
      [unroll]
      for (int i = 0; i < 4; ++i) {
         const float2 offset = float2(i & 1, i >> 1) - 0.5;
         sum += map.SampleCmpLevelZero(g_ShadowSampler, float3(uv + offset * texelSize, layer), depth);
      }
      return sum / 4.0;
   }
   [unroll]
   for (int y = -1; y <= 1; ++y) {
      [unroll]
      for (int x = -1; x <= 1; ++x) {
         sum += map.SampleCmpLevelZero(g_ShadowSampler, float3(uv + float2(x, y) * texelSize, layer), depth);
      }
   }
   return sum / 9.0;
}

// Looks a point up in one cascade. Returns false, leaving lit at 1, if the point (with the
// filter's footprint around it) falls outside the cascade's map. That never happens for
// the cascade SelectCascade chose, whose map covers a sphere around the cascade's slice of
// the view. It can for the next cascade, whose sphere surrounds its own slice and need not
// reach back into the blend band near the corners of the view.
//
// geometricNormal is the interpolated vertex normal, not the normal-mapped one: the offset
// must follow the surface the shadow map recorded.
bool SampleShadowCascade(float3 worldPosition, float3 geometricNormal, float3 directionToLight, uint cascade, out float lit) {
   lit = 1.0;

   // The offset grows as the surface turns away from the light, where acne is worst. A
   // face pointing straight at the light needs little, but not nothing: there the depth
   // bias does nothing either (its slope term is 0 for a face square to the light, and it
   // has no constant term, see the shadow pipelines), and a curved mesh's facets, which the
   // map records, lean a little from the smooth normal, enough to shadow themselves in
   // blotches the shape of the facets. So the offset keeps a quarter of its full size. It
   // is a texel or so of the cascade's own map, so further cascades, with bigger texels,
   // move points further.
   const float nDotL = saturate(dot(geometricNormal, directionToLight));
   const float offset = g_Frame.cascadeNormalOffsets[cascade] * max(1.0 - nDotL, 0.25);
   const float4 lightClip = mul(float4(worldPosition + geometricNormal * offset, 1.0), g_Frame.cascadeViewProjections[cascade]);

   // The light's projection is orthographic, so w is 1 and there is no divide. Clip space
   // has +y up and texture coordinates +v down.
   const float2 uv = float2(lightClip.x * 0.5 + 0.5, lightClip.y * -0.5 + 0.5);
   const float depth = lightClip.z;

   // The 3x3 grid of bilinear lookups reads up to two texels either side of the point.
   float width, height, layerCount;
   g_ShadowMap.GetDimensions(width, height, layerCount);
   const float2 texelSize = 1.0 / float2(width, height);
   const float2 margin = 2.0 * texelSize;
   if (any(uv < margin) || any(uv > 1.0 - margin) || depth < 0.0 || depth > 1.0) {
      return false;
   }

   lit = FilterShadowMap(g_ShadowMap, uv, cascade, depth);
   return true;
}

// How much of the shadow-casting light reaches a point: 0 in shadow, 1 lit, and in between
// at softened edges and in the bands where one cascade fades into the next.
float SampleShadow(float3 worldPosition, float3 geometricNormal, float3 directionToLight, CascadeChoice choice) {
   if (choice.fade >= 1.0) {
      return 1.0;
   }
   float lit;
   SampleShadowCascade(worldPosition, geometricNormal, directionToLight, choice.cascade, lit);
   if (choice.blend > 0.0) {
      float nextLit;
      if (SampleShadowCascade(worldPosition, geometricNormal, directionToLight, choice.cascade + 1, nextLit)) {
         lit = lerp(lit, nextLit, choice.blend);
      }
   }
   return lerp(lit, 1.0, choice.fade);
}

// Spot and point lights
// ----------------------
//
// A spot or point light is at a point, so it sees the scene in perspective: through one
// projection along its axis for a spot light, and through six 90 degree ones, the faces of
// a cube, for a point light. Both use the engine's reversed-Z projection with the far plane
// at infinity, so the depth stored is near / distance along the view axis.
//
// Their texels grow with distance from the light, so the normal offset does too: about one
// and a half texels at the point's distance.

// How much of a spot light reaches a point: 0 in shadow, 1 lit.
float SampleSpotShadow(float3 worldPosition, float3 geometricNormal, Light light) {
   const float3 toLight = light.position - worldPosition;
   const float distance = length(toLight);
   const float nDotL = saturate(dot(geometricNormal, toLight / distance));
   const float offset = 1.5 * g_Frame.spotShadowTexelScales[light.shadowIndex] * distance * max(1.0 - nDotL, 0.25);
   const float4 lightClip = mul(float4(worldPosition + geometricNormal * offset, 1.0), g_Frame.spotShadowViewProjections[light.shadowIndex]);

   // A perspective projection needs the divide by w. Points behind the light (w <= 0) are
   // outside its cone and receive no light anyway.
   if (lightClip.w <= 0.0) {
      return 1.0;
   }
   const float3 ndc = lightClip.xyz / lightClip.w;
   const float2 uv = float2(ndc.x * 0.5 + 0.5, ndc.y * -0.5 + 0.5);
   // Outside the map, past the edge of the cone, the sampler's border leaves points lit.
   return FilterShadowMap(g_SpotShadowMaps, uv, light.shadowIndex, ndc.z);
}

// How much of a point light reaches a point: 0 in shadow, 1 lit.
//
// The cube is looked up by the direction from the light, and the GPU picks the face: the
// one along the direction's largest component. That component is also the distance along
// that face's view axis, so the depth to compare with is near / largest component, with no
// matrices needed. The cube's faces were rendered in the layout the GPU samples them in
// (see CreateCubeFaceViewMatrix), so the world-space direction is used as it is.
float SamplePointShadow(float3 worldPosition, float3 geometricNormal, Light light) {
   float width, height, cubeCount;
   g_PointShadowMaps.GetDimensions(width, height, cubeCount);
   // A face is 2 units across at distance 1 along its axis.
   const float texelScale = 2.0 / width;

   const float3 fromLight = worldPosition - light.position;
   const float distance = length(fromLight);
   const float nDotL = saturate(dot(geometricNormal, -fromLight / distance));
   const float offset = 1.5 * texelScale * distance * max(1.0 - nDotL, 0.25);
   const float3 direction = fromLight + geometricNormal * offset;

   const float3 a = abs(direction);
   const float major = max(a.x, max(a.y, a.z));
   const float depth = g_Frame.pointShadowNear / major;

   // The same 3x3 filter as for flat maps, with the grid laid out in the plane of the face:
   // the two axes other than the largest, one texel apart at the face's distance. Near a
   // face's edge the grid reaches onto the next face, which the GPU handles, though the
   // depth compared there is still the one for this face.
   const float3 axisU = a.x == major ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
   const float3 axisV = a.z == major ? float3(0.0, 1.0, 0.0) : float3(0.0, 0.0, 1.0);
   const float step = texelScale * major;
   float sum = 0.0;
   [unroll]
   for (int y = -1; y <= 1; ++y) {
      [unroll]
      for (int x = -1; x <= 1; ++x) {
         const float3 sampleDirection = direction + (x * axisU + y * axisV) * step;
         sum += g_PointShadowMaps.SampleCmpLevelZero(g_ShadowSampler, float4(sampleDirection, light.shadowIndex), depth);
      }
   }
   return sum / 9.0;
}

// ------------------------------------------------------------------------------------
// Light clusters
// ------------------------------------------------------------------------------------

// The lights that reach the cluster a pixel is in (see LightClusters.h). pixel is its SV_Position.
// The same as FindLightCluster in LightClusters.cpp.
LightCluster FindLightCluster(float2 pixel, float3 worldPosition) {
   const float depth = dot(worldPosition - g_Frame.cameraPosition, g_Frame.cameraForward);
   const uint2 tile = min(uint2(pixel * g_Frame.lightClusterScale), uint2(LIGHT_CLUSTER_COLUMNS, LIGHT_CLUSTER_ROWS) - 1);
   // The max keeps the logarithm finite where multisampling shades a point just off the edge of a
   // triangle, which can be behind the camera.
   const float slice = log2(max(depth, 1e-6)) * g_Frame.lightClusterSliceScale + g_Frame.lightClusterSliceBias;
   const uint sliceIndex = uint(clamp(slice, 0.0, float(LIGHT_CLUSTER_SLICES - 1)));
   return g_LightClusters[(sliceIndex * LIGHT_CLUSTER_ROWS + tile.y) * LIGHT_CLUSTER_COLUMNS + tile.x];
}

// The light cluster view's color for a number of lights: black for none, then from blue through
// green and yellow to red.
float3 GetLightCountColor(uint lightCount) {
   if (lightCount == 0) {
      return float3(0.0);
   }
   const float heat = saturate(float(lightCount) / LIGHT_CLUSTER_VIEW_MAX);
   return saturate(float3(4.0 * heat - 2.0, 2.0 - abs(4.0 * heat - 2.0), 2.0 - 4.0 * heat));
}

// How much the model matrix stretches lengths along the surface's normal: what a thickness in
// the mesh's own space becomes in world space. A normal n_o in the mesh's space becomes
// n_w = n_o M^-T in world space (see VertexMain), so n_o = n_w M^T, and a length along it is
// scaled by |n_o M| / |n_o|. For a rotation with a uniform scale this is the scale.
float GetScaleAlongNormal(float3 worldNormal) {
   const float3x3 linear = (float3x3)g_Draw.model;
   const float3 meshNormal = mul(linear, worldNormal);
   return length(mul(meshNormal, linear)) / max(length(meshNormal), 1e-8);
}

// The light arriving from behind a transmissive surface, along the refracted ray, from the copy
// of the opaque scene, already exposed (see Transmission in Pbr.slang).
//
// The ray is assumed to leave the object a fixed distance along the refracted direction, the
// surface's thickness: that exit point is projected into the copy and sampled there. This is
// glTF's model (KHR_materials_volume) and the Khronos sample viewer's. The second interface, where
// the ray leaves, is ignored, so a solid glass ball bends light once, like a thick lens, rather
// than twice. A thin-walled surface has no thickness, so it samples the copy just behind its own
// pixel, unbent.
//
// Rough surfaces read a blurrier level of the copy's chain. Each level is twice as blurred as the
// one before, so the level grows with the logarithm of the blur's width; the Khronos sample
// viewer's heuristic scales the copy's full chain by the roughness, and by how far the index of
// refraction is from 1, since an interface that barely bends light barely blurs it however
// rough. It ignores how far behind the surface the background is.
float3 SampleTransmission(Surface surface, float3 worldPosition, float3 v) {
   const float3 direction = GetTransmissionDirection(surface, v);
   const float4 clip = mul(float4(worldPosition + direction * surface.transmissionThickness, 1.0), g_Frame.viewProjection);
   // Clip space has +y up and texture coordinates +v down. A point behind the eye (a thick
   // surface seen from very close) has no place on screen: it falls back to the surface's own.
   const float4 surfaceClip = mul(float4(worldPosition, 1.0), g_Frame.viewProjection);
   const float4 exitClip = clip.w > 1e-4 ? clip : surfaceClip;
   const float2 uv = float2(exitClip.x / exitClip.w * 0.5 + 0.5, exitClip.y / exitClip.w * -0.5 + 0.5);

   float width, height, mipCount;
   g_SceneColor.GetDimensions(0, width, height, mipCount);
   const float roughness = GetBaseRoughness(surface);
   const float level = min(log2(max(width, height)) * roughness * saturate(2.0 * surface.specularIor - 2.0), mipCount - 1.0);
   return g_SceneColor.SampleLevel(g_SceneColorSampler, uv, level).rgb;
}

// The scale along each of the mesh's axes: the lengths of the model matrix's first three rows,
// which are where the mesh's x, y and z axes end up in the world (see GetScaleAlongNormal for
// the same idea along any direction). Assumes the matrix has no shear, as transforms built from
// a translation, rotation and scale do not.
float3 GetModelScale() {
   return float3(length(g_Draw.model[0].xyz), length(g_Draw.model[1].xyz), length(g_Draw.model[2].xyz));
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
   output.objectPosition = input.position * GetModelScale();
   return output;
}

// The grid pattern drawn over a surface's base color (see ApplyGridPattern). In object space,
// the world-space normal is turned into the mesh's space: with the scale divided out, the model
// matrix's rows are an orthonormal rotation R taking mesh directions to world ones, and its
// inverse is its transpose, so each mesh-space component is the dot product with a row.
//
// The interpolated vertex normal chooses between the projections, not the normal-mapped one,
// so that a bumpy normal map does not break up the lines. On a smooth-shaded mesh with sharp
// corners, such as a box whose normals are averaged at its corners, the projections blend
// across each face; give such meshes hard edges, or raise the blend sharpness.
float3 ApplyMaterialGrid(const float3 color, const VertexOutput input, const float3 worldNormal) {
   GridPattern pattern;
   pattern.lineColor = g_Material.gridLineColor;
   pattern.floorColor = g_Material.gridFloorColor;
   pattern.wallColor = g_Material.gridWallColor;
   pattern.cellSize = g_Material.gridCellSize;
   pattern.subdivisions = g_Material.gridSubdivisions;
   pattern.lineWidth = g_Material.gridLineWidth;
   pattern.secondaryLineWidth = g_Material.gridSecondaryLineWidth;
   pattern.secondaryStrength = g_Material.gridSecondaryStrength;
   pattern.checkerStrength = g_Material.gridCheckerStrength;
   pattern.blendSharpness = g_Material.gridBlendSharpness;
   if (g_Material.gridSpace == GRID_SPACE_OBJECT) {
      const float3 scale = max(GetModelScale(), 1e-20);
      const float3 objectNormal = float3(dot(worldNormal, g_Draw.model[0].xyz / scale.x), dot(worldNormal, g_Draw.model[1].xyz / scale.y), dot(worldNormal, g_Draw.model[2].xyz / scale.z));
      return ApplyGridPattern(pattern, color, input.objectPosition, objectNormal);
   }
   return ApplyGridPattern(pattern, color, input.worldPosition, worldNormal);
}

// The alpha a cut-out (alpha-tested) surface outputs under alpha to coverage, where the
// hardware turns alpha into the fraction of the pixel's samples the fragment covers.
//
// Used as it is, the texture's alpha would make a soft, see-through fringe: a texel of alpha
// 0.3 would cover about a third of the samples, although alpha testing would have cut it
// away entirely. Instead the edge is sharpened (Ben Golus, "Anti-aliased Alpha Test: The
// Esoteric Alpha To Coverage", 2017): the distance from the cutoff, in units of how much
// alpha changes from one pixel to the next (fwidth), plus 0.5. That is 0.5 exactly on the
// cutoff, where alpha testing draws the edge, and reaches 0 or 1 within about half a pixel
// either side. So the outline is where alpha testing puts it, but its stair steps become a
// ramp a pixel wide, however much the texture is magnified or minified.
float CoverageAlpha(float alpha, float cutoff) {
   return saturate((alpha - cutoff) / max(fwidth(alpha), 1e-4) + 0.5);
}

// Shades one fragment of a surface, for both of the main pass's fragment shaders, below.
//
// isPlain is a constant in each, so the compiler drops from PlainFragmentMain everything behind it:
// the discard, and with features at 0, every optional layer.
[ForceInline]
float4 ShadeFragment(VertexOutput input, bool isFrontFace, bool isPlain) {
   // sRGB textures (and the white placeholder) are decoded to linear values as they are
   // sampled.
   const float4 baseColorTexel = g_BaseColor.Sample(g_Sampler, input.uv);
   float opacity = g_Material.geometryOpacity * baseColorTexel.a;
   // Only cut-outs have a cutoff above 0. With alpha to coverage, their alpha becomes their
   // coverage of the pixel; fragments that cover nothing are still discarded, before any
   // lighting is spent on them. Otherwise the holes are cut out here.
   if (!isPlain) {
      if (g_Material.alphaCutoff > 0.0 && g_Frame.isAlphaToCoverageEnabled != 0) {
         opacity = CoverageAlpha(opacity, g_Material.alphaCutoff);
         if (opacity <= 0.0) {
            discard;
         }
      } else if (opacity < g_Material.alphaCutoff) {
         discard;
      }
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
   // neither is normalised first. Only the final normal is (see DecodeNormalMap).
   const float3 bitangent = cross(vertexNormal, tangent.xyz) * tangent.w;
   const float3 normal = DecodeNormalMap(g_Normal.Sample(g_Sampler, input.uv).xy, g_Material.normalScale, vertexNormal, tangent.xyz, bitangent);

   const float4 metalnessRoughness = g_MetalnessRoughness.Sample(g_Sampler, input.uv);
   Surface surface = (Surface)0;
   // The optional layers. Which textures there are to read is asked of the material itself, since
   // plain materials have those too.
   surface.features = isPlain ? 0 : g_Material.features;
   surface.baseWeight = g_Material.baseWeight;
   surface.baseColor = g_Material.baseColor * baseColorTexel.rgb;
   // The branch goes the same way for every pixel of a draw, so the pattern's derivatives are
   // well defined inside it (see GridPattern.slang).
   if (HasFeature(surface, MATERIAL_FEATURE_GRID)) {
      surface.baseColor = ApplyMaterialGrid(surface.baseColor, input, normalize(input.normal));
   }
   surface.baseMetalness = saturate(g_Material.baseMetalness * metalnessRoughness.b);
   surface.baseDiffuseRoughness = g_Material.baseDiffuseRoughness;
   surface.specularWeight = g_Material.specularWeight;
   if (HasTexture(MATERIAL_FEATURE_SPECULAR_WEIGHT_TEXTURE)) {
      surface.specularWeight *= g_SpecularWeight.Sample(g_Sampler, input.uv).a;
   }
   surface.specularColor = g_Material.specularColor;
   if (HasTexture(MATERIAL_FEATURE_SPECULAR_COLOR_TEXTURE)) {
      surface.specularColor *= g_SpecularColor.Sample(g_Sampler, input.uv).rgb;
   }
   surface.specularRoughness = saturate(g_Material.specularRoughness * metalnessRoughness.g);
   surface.specularIor = g_Material.specularIor;
   surface.emission = g_Material.emission;
   if (HasTexture(MATERIAL_FEATURE_EMISSION_TEXTURE)) {
      surface.emission *= g_EmissionColor.Sample(g_Sampler, input.uv).rgb;
   }
   surface.normal = normal;

   // The optional layers. Each is read only by materials that use it, behind a branch that
   // goes the same way for every pixel of a draw, so a material without them pays for the
   // test and nothing else (see docs/Lighting.md).
   if (HasFeature(surface, MATERIAL_FEATURE_ANISOTROPY)) {
      // geometry_tangent: the mesh's tangent, turned about the normal by the material's
      // rotation, then by the anisotropy texture's direction, which is in the mesh's tangent
      // space as KHR_materials_anisotropy defines it. It is made perpendicular to the
      // normal-mapped normal, so that the frame stays orthonormal on a bumpy surface.
      const bool hasTangent = dot(tangent.xyz, tangent.xyz) > 1e-6;
      const float3 meshTangent = hasTangent ? tangent.xyz : GetAnyTangent(vertexNormal);
      const float3 meshBitangent = hasTangent ? bitangent : cross(vertexNormal, meshTangent);
      float2 direction = float2(1.0, 0.0);
      float strength = 1.0;
      if ((g_Material.features & MATERIAL_FEATURE_ANISOTROPY_TEXTURE) != 0) {
         const float3 texel = g_Anisotropy.Sample(g_Sampler, input.uv).rgb;
         direction = SafeNormalize(float3(texel.rg * 2.0 - 1.0, 0.0)).xy;
         strength = texel.b;
      }
      const float2 rotation = g_Material.tangentRotation;
      direction = float2(rotation.x * direction.x - rotation.y * direction.y, rotation.y * direction.x + rotation.x * direction.y);
      const float3 turned = direction.x * meshTangent + direction.y * meshBitangent;
      surface.tangent = normalize(turned - normal * dot(normal, turned));
      surface.bitangent = cross(normal, surface.tangent);
      surface.specularRoughnessAnisotropy = saturate(g_Material.specularRoughnessAnisotropy * strength);
   }
   if (HasFeature(surface, MATERIAL_FEATURE_THIN_FILM)) {
      surface.thinFilmWeight = saturate(g_Material.thinFilmWeight * g_ThinFilmWeight.Sample(g_Sampler, input.uv).r);
      surface.thinFilmThickness = lerp(g_Material.thinFilmThicknessMin, g_Material.thinFilmThickness, g_ThinFilmThickness.Sample(g_Sampler, input.uv).g);
      surface.thinFilmIor = g_Material.thinFilmIor;
   }
   if (HasFeature(surface, MATERIAL_FEATURE_COAT)) {
      surface.coatWeight = saturate(g_Material.coatWeight * g_CoatWeight.Sample(g_Sampler, input.uv).r);
      surface.coatColor = g_Material.coatColor;
      surface.coatRoughness = saturate(g_Material.coatRoughness * g_CoatRoughness.Sample(g_Sampler, input.uv).g);
      surface.coatIor = g_Material.coatIor;
      surface.coatDarkening = g_Material.coatDarkening;
      surface.coatNormal = DecodeNormalMap(g_CoatNormal.Sample(g_Sampler, input.uv).xy, g_Material.coatNormalScale, vertexNormal, tangent.xyz, bitangent);
   }
   if (HasFeature(surface, MATERIAL_FEATURE_TRANSMISSION)) {
      surface.transmissionWeight = saturate(g_Material.transmissionWeight * g_TransmissionWeight.Sample(g_Sampler, input.uv).r);
      surface.transmissionColor = g_Material.transmissionColor;
      surface.transmissionDepth = g_Material.transmissionDepth;
      const float meshThickness = g_Material.transmissionThickness * g_TransmissionThickness.Sample(g_Sampler, input.uv).g;
      surface.transmissionThickness = meshThickness * GetScaleAlongNormal(normalize(vertexNormal));
   }
   if (HasFeature(surface, MATERIAL_FEATURE_FUZZ)) {
      surface.fuzzWeight = g_Material.fuzzWeight;
      surface.fuzzColor = g_Material.fuzzColor * g_FuzzColor.Sample(g_Sampler, input.uv).rgb;
      surface.fuzzRoughness = saturate(g_Material.fuzzRoughness * g_FuzzRoughness.Sample(g_Sampler, input.uv).a);
   }

   const float3 v = normalize(g_Frame.cameraPosition - input.worldPosition);

   // Ambient occlusion: the material's occlusion texture, for creases in the mesh itself, and
   // the screen-space ambient occlusion, for everything around it. Both estimate how much of
   // the environment the point sees, and a crease in the mesh is often seen by both, so they
   // are combined by taking the smaller rather than multiplied, which would darken it twice.
   // Transparent surfaces keep only their material's: the screen-space value at their pixel
   // belongs to the opaque surface behind them. SV_Position is the pixel's centre, so
   // truncating it gives its texel, with or without multisampling.
   float occlusion = 1.0;
   if (HasTexture(MATERIAL_FEATURE_PACKED_OCCLUSION)) {
      occlusion = lerp(1.0, metalnessRoughness.r, g_Material.occlusionStrength);
   } else if (HasTexture(MATERIAL_FEATURE_OCCLUSION_TEXTURE)) {
      occlusion = lerp(1.0, g_Occlusion.Sample(g_Sampler, input.uv).r, g_Material.occlusionStrength);
   }
   if (g_Frame.isAmbientOcclusionEnabled != 0 && g_Draw.isTransparent == 0) {
      const float screenOcclusion = g_AmbientOcclusion.Load(int3(int2(input.position.xy), 0));
      occlusion = min(occlusion, lerp(1.0, screenOcclusion, g_Frame.ambientOcclusionStrength));
   }
   const float3 diffuseOcclusion = GetMultiBounceOcclusion(occlusion, surface.baseColor);
   const float specularOcclusion = GetSpecularOcclusion(occlusion, saturate(dot(normal, v)), GetBaseRoughness(surface));

   EnvironmentMaps environment;
   environment.irradiance = g_IrradianceMap;
   environment.specular = g_SpecularMap;
   environment.specularMipCount = g_Frame.specularMipCount;
   environment.brdfLookupTable = g_BrdfLookupTable;
   environment.linearSampler = g_EnvironmentSampler;
   environment.worldToEnvironment = g_Frame.worldToEnvironment;
   environment.intensity = g_Frame.environmentIntensity;

   const CascadeChoice cascade = SelectCascade(input.worldPosition);
   const SurfaceView view = PrepareSurfaceView(surface, v, LookUpBaseAlbedo(surface, v, environment), LookUpCoatAlbedo(surface, v, environment));
   float3 radiance = ShadeEnvironment(surface, view, environment, diffuseOcclusion, specularOcclusion);
   // First the lights that reach everywhere, then those listed in the pixel's cluster.
   const LightCluster cluster = FindLightCluster(input.position.xy, input.worldPosition);
   for (uint i = 0; i < g_Frame.unboundedLightCount + cluster.lightCount; ++i) {
      const uint lightIndex = i < g_Frame.unboundedLightCount ? i : g_LightIndices[cluster.firstIndex + i - g_Frame.unboundedLightCount];
      const Light light = g_Lights[lightIndex];
      float3 lightRadiance = ShadeLight(surface, view, input.worldPosition, light);
      // Points a light does not reach anyway skip its shadow map lookups.
      if (any(lightRadiance > 0.0)) {
         const float3 geometricNormal = normalize(vertexNormal);
         if (lightIndex == g_Frame.shadowLightIndex) {
            lightRadiance *= SampleShadow(input.worldPosition, geometricNormal, -light.direction, cascade);
         } else if (!isPlain && light.shadowIndex != NO_SHADOW && light.type == LIGHT_TYPE_SPOT) {
            lightRadiance *= lerp(1.0, SampleSpotShadow(input.worldPosition, geometricNormal, light), light.shadowWeight);
         } else if (!isPlain && light.shadowIndex != NO_SHADOW && light.type == LIGHT_TYPE_POINT) {
            lightRadiance *= lerp(1.0, SamplePointShadow(input.worldPosition, geometricNormal, light), light.shadowWeight);
         }
      }
      radiance += lightRadiance;
   }

   // Red, green, blue and yellow, nearest cascade first, fading where the cascades blend.
   if (!isPlain && g_Frame.isCascadeViewEnabled != 0 && g_Frame.shadowLightIndex != NO_SHADOW) {
      const float3 tints[CASCADE_COUNT] = {float3(1.0, 0.3, 0.3), float3(0.3, 1.0, 0.3), float3(0.3, 0.3, 1.0), float3(1.0, 1.0, 0.3)};
      const uint next = min(cascade.cascade + 1, CASCADE_COUNT - 1);
      radiance *= lerp(tints[cascade.cascade], tints[next], cascade.blend);
   }

   // Emission is a luminance, in nits, like reflected light, so it is exposed with it: an
   // emitter is brighter on screen in a dark scene, where the camera opens up, than in
   // daylight.
   radiance += EvaluateEmission(surface, view);
   float3 color = radiance * g_Frame.exposure;

   // What is seen through a transmissive surface: the light from behind it, from the copy of the
   // scene, absorbed by the medium over the distance the ray travels inside, and weighted by what
   // the layers above let through. The copy is already exposed.
   if (HasFeature(surface, MATERIAL_FEATURE_TRANSMISSION)) {
      const float3 behind = SampleTransmission(surface, input.worldPosition, v);
      const float3 absorption = EvaluateTransmissionAbsorption(surface.transmissionColor, surface.transmissionDepth, surface.transmissionThickness);
      color += behind * absorption * EvaluateTransmissionWeight(surface, view);
   }

   // In place of the surface, shaded a little by its angle to the eye so that its shape still shows.
   if (!isPlain && g_Frame.isLightClusterViewEnabled != 0) {
      color = GetLightCountColor(cluster.lightCount) * (0.25 + 0.75 * saturate(dot(normal, v)));
   }

   // The HDR image is 16-bit float, whose largest value is 65504. A smooth surface seen at a
   // grazing angle can legitimately reflect far more than that from a bright light (GGX's
   // peak grows as 1 / alpha^2 and the visibility term as 1 / N.V), and a value that does not
   // fit is stored as infinity. Bloom then averages it with weights that give infinity * 0 =
   // NaN, and the NaN spreads through every mip it touches, appearing as large black blocks.
   // Clamping to the format's range, as Filament does, keeps the pixel as bright as it can be
   // stored and nothing worse.
   color = min(color, HALF_MAX);

   // Exposed but not tone mapped: the target is the view's HDR image, which ToneMap.slang
   // turns into display values once everything is drawn. Blended surfaces therefore blend
   // light with light. Alpha only matters for blended materials, and for cut-outs drawn with
   // alpha to coverage, whose coverage it is: a transmissive surface that is not blended is
   // drawn with an opaque pipeline, which ignores it.
   return float4(color, opacity);
}

// Any surface.
[shader("fragment")]
float4 FragmentMain(VertexOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target {
   return ShadeFragment(input, isFrontFace, false);
}

// Surfaces that are not cut-outs and use no optional layer, which most are, in views without spot
// or point light shadows, the cascade view or the light cluster view (see "Plain surfaces" in
// docs/SceneRenderer.md). The result is FragmentMain's.
//
// FragmentMain skips what a surface does not use too, but the GPU still pays for the code being
// there. A shader is given registers for its hungriest path, taken or not, and one that needs many
// runs on fewer pixels at once. And one that may discard cannot have its depth written before it
// has run, so what is behind it is rejected later, or not at all.
[shader("fragment")]
float4 PlainFragmentMain(VertexOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target {
   return ShadeFragment(input, isFrontFace, true);
}


// ------------------------------------------------------------------------------------
// Shadow pass
// ------------------------------------------------------------------------------------
//
// Renders one cascade of the shadow map: depth only, from the light. Opaque materials need
// only the vertex shader, since the rasteriser produces depth by itself. Cut-out (alpha mask) materials
// also need ShadowFragmentMain, so that their holes, such as the gaps between leaves, let
// light through.

// Only the vertex attributes the shadow pass reads. D3D12 requires the pipeline to provide
// every input the vertex shader declares, and Vulkan warns about attributes it provides
// that the shader does not read, so the shadow pass declares its own subset of VertexInput.
struct ShadowVertexInput {
   [[vk::location(0)]] float3 position : POSITION;
   [[vk::location(2)]] float2 uv : TEXCOORD0;
};

struct ShadowPassConstants {
   // Takes world space to the clip space of the cascade being rendered.
   float4x4 viewProjection;
};

// Not b0, where the main pass has its FrameConstants: the shadow pass's frame set holds only
// this. Its register differs so that the two never claim the same binding.
ConstantBuffer<ShadowPassConstants> g_ShadowPass : register(b1, space1);

struct ShadowVertexOutput {
   float4 position : SV_Position;
   float2 uv : TEXCOORD0;
};

[shader("vertex")]
ShadowVertexOutput ShadowVertexMain(ShadowVertexInput input) {
   const float4 worldPosition = mul(float4(input.position, 1.0), g_Draw.model);

   ShadowVertexOutput output;
   output.position = mul(worldPosition, g_ShadowPass.viewProjection);
   output.uv = input.uv;
   return output;
}

[shader("fragment")]
void ShadowFragmentMain(ShadowVertexOutput input) {
   const float alpha = g_Material.geometryOpacity * g_BaseColor.Sample(g_Sampler, input.uv).a;
   if (alpha < g_Material.alphaCutoff) {
      discard;
   }
}


// ------------------------------------------------------------------------------------
// Entity id pass
// ------------------------------------------------------------------------------------
//
// Writes the id of the entity each pixel shows, so that the editor can find what is under
// the mouse by reading back one pixel. It reuses ShadowVertexMain, with the camera's
// view-projection as the pass's constants, since it too needs only positions and texture
// coordinates.
//
// Every surface is drawn as if opaque, blended ones included: clicking a window should pick
// the window. Cut-out materials still discard their holes, so clicking through the gap
// between two leaves picks what is behind them. Materials that are not cut-outs have an
// alphaCutoff of 0, and alpha is never below 0, so for them the test never discards.

[shader("fragment")]
uint PickFragmentMain(ShadowVertexOutput input) : SV_Target {
   const float alpha = g_Material.geometryOpacity * g_BaseColor.Sample(g_Sampler, input.uv).a;
   if (alpha < g_Material.alphaCutoff) {
      discard;
   }
   return g_Draw.entityId;
}
