# Asset Import

This document describes how source models get into the engine: the glTF and FBX importers, the model representation they produce, and how images are prepared for the GPU. [AssetSystem.md](AssetSystem.md) describes what happens next: compiling the result into assets, and loading them. `ModelViewer` is the example that uses all of it, through the [scene renderer](SceneRenderer.md).

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `ImportGltf` | `PikzelAssetPipeline/GltfImporter.h` | Reads a `.gltf` or `.glb` file into a `ModelData`. |
| `ImportFbx` | `PikzelAssetPipeline/FbxImporter.h` | Reads an `.fbx` file into a `ModelData`. |
| `GenerateTangents` | `Asset/Tangents.h` | MikkTSpace tangents for an indexed triangle list, shared by both importers. |
| `ModelData`, `MeshData`, `SubmeshData`, `MeshVertex`, `MaterialData`, `NodeData` | `Asset/ModelData.h` | The engine's in-memory model: geometry, materials, images and node hierarchy. |
| `ComputeWorldTransforms` | `Asset/ModelData.h` | Each node's transform into model space, from the hierarchy. |
| `ImageData`, `ColorSpace`, `ImageFormat` | `Asset/Image.h` | An image (RGBA8, or block-compressed) with its mip chain. |
| `GenerateMipChain` | `Asset/Image.h` | Mip generation in the image's color space. |
| `DecodeImage` | `PikzelAssetPipeline/ImageFile.h` | PNG/JPEG/TGA decoding and DDS reading. |

## Three representations, kept apart

A model passes through three forms:

1. **The source file** (glTF or FBX). Whatever the authoring tool wrote: JSON or binary, external or embedded buffers, many possible component types, PNG or JPEG images, node transforms as matrices or as components.
2. **`ModelData`.** The engine's own description of a model, defined by the engine rather than by any file format. Every mesh is an indexed triangle list with one fixed vertex layout, every image is RGBA8 with a full mip chain (or, from a DDS file, the format and mip levels the file holds), and every node transform is rotation, translation and scale.
3. **Compiled assets.** `ModelData` split into a model, meshes, materials and textures, each saved in a binary file that loads without parsing (see [AssetSystem.md](AssetSystem.md)). The renderer creates GPU resources from these.

The importers turn (1) into (2) and need no GPU, so they run in tests and in the command-line asset compiler. The renderer never sees glTF or FBX. The importers are in `PikzelAssetPipeline`, a library the engine does not depend on (see [Two libraries](AssetSystem.md#two-libraries)), and it links fastgltf, ufbx, stb_image and dds-ktx `PRIVATE`, so no header exposes them.

The asset database (see [AssetSystem.md](AssetSystem.md)) runs the importer once per source, when the source changes, does the expensive processing (decoding, mip generation, [texture compression](AssetSystem.md#texture-compression) and [mesh optimisation](AssetSystem.md#mesh-optimisation)), and saves the result in a form that loads without parsing. `ModelData` is the input to that step, so the importer knows nothing about compiled assets, and the renderer nothing about glTF. ModelViewer, which shows any glTF or FBX file without a project, still imports directly when it starts, so it shows textures uncompressed and meshes as the file orders them.

## The glTF importer

[fastgltf](https://github.com/spnda/fastgltf) does the parsing: JSON (with simdjson), GLB containers, loading external buffers, decoding base64 data URIs, and reading accessor data in any component type glTF allows (including normalised integers from `KHR_mesh_quantization`). The importer converts the result into `ModelData`.

### Geometry

All of a model's vertices and indices go into two shared arrays, `ModelData::vertices` and `ModelData::indices`. Each glTF *primitive* becomes a `SubmeshData`: a range of indices, the first vertex those indices count from (`baseVertex`), a material and bounds. A renderer can then use a single vertex buffer and a single index buffer for the whole model and bind them once, drawing each submesh with `DrawIndexed(indexCount, 1, firstIndex, baseVertex)`. Indices stay relative to their own submesh, so they do not depend on where the submesh landed in the shared arrays.

Each primitive is normalised on the way in:

- **Indices.** Non-indexed primitives get indices generated (by fastgltf). Indices are always 32-bit, so one index buffer type serves every model. Each index is checked against the vertex count.
- **Topology.** Triangle strips and fans are converted to triangle lists. Every other strip triangle has its first two vertices swapped, so all triangles keep the same winding. Point and line primitives are skipped.
- **Normals.** glTF requires flat shading when a primitive has no normals. Flat normals cannot be shared between triangles, so the primitive is "unwelded": each triangle gets three vertices of its own, all carrying the face normal.
- **Attributes.** Position, normal, the first texture coordinate set and the tangent are kept (`MeshVertex`, 48 bytes). More texture coordinate sets and vertex colors will be added when the renderer needs them.
- **Joints and weights.** A skinned primitive's first set of joints and weights (`JOINTS_0`, `WEIGHTS_0`) go into `ModelData::skinVertices` as `SkinVertex` (four 16-bit joint indices and four weights, 24 bytes), parallel to `vertices`, rather than into `MeshVertex`: most meshes are not skinned, and the renderer reads skin data only in its skinning pass. Weights are clamped to be non-negative and normalised to sum to 1, and a joint with no weight is set to 0, so it refers to nothing in particular. A primitive of a skinned mesh without joints is bound wholly to joint 0, and reported. A second set (`JOINTS_1`) is reported and ignored, so a vertex has at most four joints. Vertices of unskinned meshes have zero weights, so the array stays parallel.
- **Tangents.** Tangents in the file are used as they are. A primitive with texture coordinates whose file gives no tangents gets them generated with [MikkTSpace](http://www.mikktspace.com/), as glTF requires, because that is the frame normal-map baking tools assume. MikkTSpace works per triangle corner, so the triangles are split into separate corners, given tangents, and identical corners are merged back into shared vertices. Tangents are generated whether or not the imported material has a normal map, since a material that has one can be assigned in the editor later, and every vertex has room for a tangent anyway; the cost is import time only. Primitives without texture coordinates are left with zero tangents, and the shader ignores a normal map on them. See [Normal mapping](Lighting.md#normal-mapping).
- **Bounds.** Computed from the vertices, rather than trusted from the accessor's optional `min`/`max`.

### Materials

glTF materials are metallic-roughness PBR materials. The engine's materials are [OpenPBR](https://academysoftwarefoundation.github.io/OpenPBR/) materials (see [Lighting](Lighting.md#the-brdf)), and glTF's model is close to a subset of OpenPBR's base and specular layers, so the importer converts each material as it reads it, and `MaterialData` holds OpenPBR's parameters only (`ImportMaterial` in `GltfImporter.cpp`):

| glTF | OpenPBR | Notes |
|---|---|---|
| `baseColorFactor` RGB, `baseColorTexture` | `base_color` | |
| `baseColorFactor` alpha, texture alpha | `geometry_opacity` | The texture keeps both; the alpha mode and cutoff stay engine settings. |
| `metallicFactor` | `base_metalness` | |
| `roughnessFactor` | `specular_roughness` | Both are perceptual roughness, α = r². The metallic-roughness texture keeps glTF's packing: roughness in green, metalness in blue. |
| `KHR_materials_ior` | `specular_ior` | glTF's default, without the extension, is 1.5, as OpenPBR's is. |
| `KHR_materials_specular` factor and texture | `specular_weight` | Exact for dielectrics at the default index of refraction. OpenPBR's weight also scales a metal's reflection, glTF's does not, so a metal using the extension (rare) is dimmed by it. |
| `KHR_materials_specular` color and texture | `specular_color` | Approximate: glTF tints a dielectric's reflectance head-on only, OpenPBR its reflection at every angle, and OpenPBR's also tints a metal's edges. A color above 1, which glTF allows to make up for a dark texture, is clamped to 1, OpenPBR's limit. |
| `emissiveFactor` × `KHR_materials_emissive_strength`, `emissiveTexture` | `emission_color`, `emission_luminance` | Converted to nits by `SetGltfEmission`: the color is the value scaled so its largest channel is 1, and the luminance is that channel times `GltfEmissionLuminance` (about 39,000 nits, display white at the default exposure; see [Emission](Lighting.md#emission)). |
| `normalTexture`, `occlusionTexture` | `geometry_normal`; engine setting | Occlusion is not part of OpenPBR, and stays an engine setting, as do double-sidedness and the alpha mode. |
| `KHR_materials_clearcoat` factor, roughness and their textures | `coat_weight`, `coat_roughness` | Exact apart from darkening. Weight from the red channel, roughness from the green, as glTF packs them. `coat_ior` is 1.5, glTF's fixed value, and `coat_color` white. |
| `KHR_materials_clearcoat` normal texture and scale | `geometry_coat_normal` | |
| (none) | `coat_darkening` = 0 | glTF's coat does not darken the base, so imported coats are not darkened. A material made in the editor defaults to OpenPBR's 1. |
| `KHR_materials_sheen` color, roughness and their textures | `fuzz_weight`, `fuzz_color`, `fuzz_roughness` | Approximate: glTF's sheen is a different lobe (Estevez and Kulla's "Charlie" sheen) with no weight. The color's strongest channel becomes the weight, and the color scaled to a peak of 1 the fuzz color, so the base is dimmed about as much as glTF dims it. The roughness carries over as it is: low is fibres standing up in both, high a dusty look. |
| `KHR_materials_anisotropy` strength, rotation, texture | `specular_roughness_anisotropy`, `geometry_tangent` | Approximate. glTF keeps the roughness across the tangent and widens it along the tangent; OpenPBR keeps the average and narrows one against the other. The importer chooses the anisotropy and a new `specular_roughness` that match both of glTF's alphas, so an anisotropic material's roughness differs from glTF's. The rotation becomes the material's tangent rotation. The texture's direction (red, green) is used as glTF defines it; its strength (blue) multiplies the anisotropy rather than glTF's strength, which is only the same at 0 and 1. |
| `KHR_materials_iridescence` factor, IOR, thickness range and textures | `thin_film_weight`, `thin_film_ior`, `thin_film_thickness` | Thicknesses are converted from nanometres to micrometres. The maximum becomes `thin_film_thickness`; with a thickness texture (green), the minimum is kept too, and the texture runs between them, as in glTF. The weight comes from the red channel of its texture. |
| `KHR_materials_transmission` factor and texture | `transmission_weight` | The texture's red channel, as glTF packs it. |
| `KHR_materials_volume` absent, or `thicknessFactor` 0 | `geometry_thin_walled` true | glTF's rule: without a volume, a transmissive surface is thin-walled. |
| `KHR_materials_volume` `thicknessFactor` and texture | engine setting `transmissionThickness` | OpenPBR has no thickness: a ray tracer measures the distance through the mesh. A rasteriser needs one (see [Transmission](Lighting.md#transmission)). In metres, in the mesh's own space, as glTF gives it; the texture's green channel. |
| `KHR_materials_volume` `attenuationDistance`, `attenuationColor` | `transmission_depth`, `transmission_color` | Both in metres. glTF's default distance, infinity (no absorption), becomes a depth of 0 with a white color. |
| `baseColorFactor` of a transmissive material | `transmission_color`, multiplied in | glTF tints transmitted light by the base color; OpenPBR tints it by `transmission_color` only, the base color being the diffuse body's, which transmission replaces. So the factor is folded into the transmission color. With absorption as well, OpenPBR has only the one color, so the base color then colors the medium rather than the surface, which a warning reports. The base color *texture* is not folded in: `transmission_color` has no texture in OpenPBR. The Khronos sample assets with volumes have white base colors. |

With a white specular color and no diffuse roughness, which is every glTF material, the base's shading is unchanged apart from the layering rule and emission's units (see [How the lobes combine](Lighting.md#how-the-lobes-combine)). The specular weight and color textures are both imported as sRGB: the color must be, and sRGB formats leave the alpha channel, which holds the weight, linear. Converting at import, rather than keeping glTF's parameters and converting in the shader, means the shader, the material file and the editor know one model, and glTF is one input to it among others (FBX already). Where the conversion is approximate (sheen and anisotropy), it is because the two models' lobes differ, not because information is dropped: the values are converted to give the closest look.

Meshes with texture coordinates are given MikkTSpace tangents, which a normal map, a coat normal map or anisotropy need (`NeedsTangents` in `ModelData.h`, now only used to report a material that needs them on a mesh that cannot have them).

A primitive with no material gets glTF's default material (`GetGltfDefaultMaterial`: white, fully metallic, fully rough), which differs from OpenPBR's defaults.

A material refers to images directly. glTF puts a *texture* object in between, pairing an image with a sampler. Every texture is currently sampled the same way (repeating, trilinear, anisotropic), which is also glTF's default, so the indirection is dropped.

### Nodes and scenes

Nodes keep their hierarchy (parent and children) and their local transform as RTM's `vqvf`: a rotation quaternion, a translation and a scale. glTF allows a node to give a matrix instead; the importer asks fastgltf to decompose these, so every node has the same form. That is the form animation needs, since animation channels drive translation, rotation and scale separately.

The default scene (or the first scene, if none is marked default) decides which nodes are roots. `ComputeWorldTransforms()` walks down from the roots, combining each node's local transform with its parent's world transform. It uses an explicit stack rather than recursion, so a deep hierarchy cannot overflow the call stack.

### Skins

Each glTF skin becomes a `SkinData`: the nodes that are its joints, and an inverse bind matrix for each (identity if the file gives none), converted from glTF's column-major matrices to the engine's row vectors. A node that places a mesh with a skin refers to it through `NodeData::skin`. The importer checks that every vertex's joint indices are within the skin of each node that uses it, so that nothing downstream reads past the end of a joint array. Turning skins into skeletons is the splitter's job (see [AssetSystem.md](AssetSystem.md#skeletons)); the importer keeps glTF's form.

### Animations

Each glTF animation becomes an `AnimationData`: its name, and its channels as the file stores them (`AnimationChannelData`). A channel drives one part of one node's transform (translation, rotation or scale) with keys at times of its own, interpolated linearly (rotations spherically), as steps, or along a cubic spline whose keys each carry an in-tangent and out-tangent. The importer checks that a channel has a value for every key (three for a cubic spline) and that its times increase, so nothing downstream reads past the end of one. `SampleAnimationChannel` gives a channel's value at any time, as glTF defines it. Morph target weight channels are skipped and reported.

The importer keeps glTF's form rather than making clips: which channels belong to which skeleton, and the joint order a clip is stored in, are only known once the splitter has made the skeletons. It resamples them into clips (see [AssetSystem.md](AssetSystem.md#clips)).

### Lights

Punctual lights from `KHR_lights_punctual` (directional, point and spot) become `LightData`, and the nodes that carry them refer to them through `NodeData::light`. Intensities stay in glTF's photometric units (lux for directional lights, candela for the others). Cone angles are clamped to the valid range, and a range of zero or less is treated as unlimited. See [Lighting](Lighting.md#lights).

### What is not supported

Unsupported glTF content is either an error or skipped with a warning, never silently dropped:

- A file that *requires* an extension the importer does not know (Draco or meshopt compression, KTX2/Basis textures, ...) fails to import, because it cannot be shown correctly. Extensions that are only *used*, not required, are skipped, as the glTF specification allows, but are listed in the warning below: they often change how a model looks (`KHR_materials_dispersion` splits refracted light into colors, for example, and without it refraction is the same for every color).
- Content the importer understands but does not import yet (morph targets and their weight animations, cameras, vertex colors, extra texture coordinate sets, `KHR_texture_transform`, non-default samplers, points and lines) is collected while importing and reported in **one** warning at the end, so it is clear why a model may look different from other viewers.

## The FBX importer

Much character and animation content (Mixamo, most asset stores) is only available as FBX, so `ImportFbx` reads it into the same `ModelData`. Everything after the importer (splitting, compiling, the renderer, animation) is shared, and never knows which format a model came from.

FBX is a proprietary format with no public specification, and its scene model is far richer than glTF's. [ufbx](https://github.com/ufbx/ufbx) does the parsing and, more importantly, the evening out: a single C file, tested against the files Autodesk's FBX SDK writes, that reads binary and ASCII FBX from version 6 on and turns them into a plain scene of nodes, meshes, skins and baked animation. OpenFBX, the other common open-source choice, is smaller but leaves pivots, unit and axis conversion, animation evaluation and material conversion to the caller, which is exactly the FBX-specific work that teaches little and is easy to get subtly wrong. The importer converts ufbx's scene into `ModelData`, much as the glTF importer converts fastgltf's.

### Space and transforms

Every FBX file declares its own up axis and unit: commonly Z up (3ds Max) and centimetres (Maya, Mixamo). ufbx is asked to convert everything to the engine's right-handed, Y-up space in metres, with the conversion folded into the nodes' transforms and the vertices (`UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY`) rather than left on the scene's root node, which the importer drops: its children become `ModelData::rootNodes`.

An FBX node's transform has many more parts than translation, rotation and scale: rotation and scaling pivots and offsets, pre and post rotations, rotation orders, and a *geometry transform* that moves the node's mesh but not its children. ufbx combines all of them into one translation, rotation and scale per node, which is what `NodeData` holds. Geometry transforms are moved into the mesh's vertices, or onto a helper node between the node and its mesh when several nodes share the mesh. Nodes that do not inherit their parent's scale (Maya joints with *segment scale compensate*) are compensated for in their own transform, again with helper nodes where that cannot be done. A hierarchy whose world transforms are sheared (a rotated node under a non-uniformly scaled one) loses the shear, as it does from glTF (see `ComputeWorldTransforms`).

### Geometry

FBX meshes are polygons, and store attributes per *polygon corner*: a vertex can have a different normal or texture coordinate on each face it touches. Each material part of a mesh becomes a submesh. Its polygons are triangulated (`ufbx_triangulate_face`), each triangle corner gets a vertex of its own with all its attributes and skinning data, and identical corners are merged back into shared vertices (`ufbx_generate_indices`).

- **Texture coordinates** are flipped vertically: FBX puts (0, 0) at the bottom-left of an image, the engine (like glTF) at the top-left.
- **Normals** are generated by ufbx where the file has none, following the file's smoothing groups.
- **Tangents** in the file are ignored, and MikkTSpace tangents generated for every submesh with texture coordinates (with the same `GenerateTangents` the glTF importer uses). Exporters disagree about what FBX tangents mean, while normal map bakers agree on MikkTSpace.
- **Instancing.** One FBX mesh can be placed by several nodes, and each node can give it different materials. Each different combination becomes a `MeshData` of its own, so instances that share materials share the mesh.

### Materials and textures

FBX has many shading models: the original Lambert and Phong, and the physically based ones of 3ds Max, Maya, Stingray and Blender. ufbx maps each to one set of metallic-roughness values (`ufbx_material::pbr`), which the importer converts into `MaterialData`'s OpenPBR parameters as the glTF importer does: base color, metalness and roughness carry over, and the unitless emission is converted to nits with the same `SetGltfEmission`. Phong's specular exponent becomes a roughness, for example, and Blender's principled materials, which Blender writes as Phong materials in a fixed way, are read back as PBR.

The physically based models (3ds Max Physical, Autodesk Standard Surface, Blender's Principled BSDF) also have a coat, a sheen and a thin film, which ufbx maps too. OpenPBR was derived from Standard Surface, so they carry over much as glTF's do: the coat's weight, color, roughness, index of refraction and normal map become OpenPBR's coat, not darkened (as for glTF); the sheen, which in these models has a weight of its own, becomes the fuzz, with its weight, color (or color texture) and roughness; and the thin film's thickness, in nanometres, becomes `thin_film_thickness` in micrometres, with its index of refraction. Transmission carries over as weight (or weight texture), color and depth, the depth converted to metres from the file's unit (centimetres when the file gives none), and thin-walled from the shading model's own setting. FBX has no thickness, so an FBX transmissive material that is not thin-walled refracts and absorbs nothing until a thickness is set in its `.pkmat` file or the editor; its color is then a plain tint. A sheen roughness texture is left out: FBX scalar textures are greyscale images, and the renderer reads the fuzz roughness from alpha, where a greyscale image holds no value.

- A connected texture **replaces** the color or value it is connected to, as it does in the tools that export FBX files, so a factor is 1 wherever there is a texture. glTF's factors instead multiply their textures; an FBX file's color under a texture is usually a leftover default.
- **Roughness and metalness** usually come as two greyscale textures in FBX, while `MaterialData` (like glTF) wants one image with roughness in green and metalness in blue. The importer packs the two into one image after decoding them. A glossiness texture (used by some 3ds Max materials) is inverted as it is packed. So is a texture connected to a Lambert or Phong material's specular exponent (`ShininessExponent`), which ufbx passes on as the roughness texture although it is a gloss map, bright where the surface is shiny: Mixamo characters have one on every material. Blender writes its true roughness texture to the same property, but ufbx gives Blender's materials a shading model of their own, which is not inverted. If both maps use the same file, it is taken to be packed already.
- **Specular color maps.** A Phong material's specular color texture says how strongly each part of the surface reflects, which is what `KHR_materials_specular`'s color does, so it becomes the specular color texture. The plain color is not used: tools write their own defaults there (white, or Maya's 50% grey), which say nothing about the surface. The physically based shading models' specular parameters mean something different in each, and are left out.
- **Opacity** below 1 makes a blended material. An opacity texture can only be used if it is the base color texture, whose alpha the renderer reads, and is then a cut-out (`AlphaMode::Mask`), as such textures (foliage, hair cards, fences) almost always are.
- **Texture files.** Embedded images are decoded from the file. External ones are looked for where the file says, and then by file name next to the FBX file and in a `Textures` folder beside it or above it: a file exported on another machine often holds only paths that existed there. A texture that cannot be found is left out with a warning rather than failing the import, so the model still appears, untextured. `ListFbxDependencies` finds the same files, for the asset database to watch.

### Skins

Each FBX skin deformer becomes a `SkinData`. Its clusters are its joints: each cluster's bone node is a joint, and its *geometry to bone* matrix (the mesh's space, as bound, into the bone's) is exactly the engine's inverse bind matrix. FBX vertices can have any number of weights; ufbx sorts them, largest first, and the importer keeps four, scaled to sum to 1. A mesh with more than one skin uses the first.

### Animation

Each FBX animation stack (a *take*) becomes an `AnimationData`. FBX animates properties rather than transforms, with a cubic curve per Euler angle, in any of six rotation orders, possibly through several blended layers. Keeping that form would mean evaluating FBX's transform rules at run time, so ufbx bakes each stack instead (`ufbx_bake_anim`): it evaluates the curves and writes linearly interpolated translation, rotation and scale keys for each animated node, in the same spaces as the nodes' transforms. Curves already keyed at least 19.5 times a second are kept at their keys; others are resampled at 60 frames a second, above the usual clip rate, so that the splitter's own resampling to the clip rate (see [AssetSystem.md](AssetSystem.md#clips)) starts from an accurate curve. Empty stacks, which files without animation often still contain, are left out.

### What is not supported

As for glTF, a file that cannot be read fails, and content that is skipped is listed in one warning at the end: lights (FBX light intensities have no physical unit to convert from, so they cannot become photometric `LightData`), cameras, blend shapes, vertex colors, texture coordinate sets other than the first, texture transforms and wrap modes, opacity textures other than the base color texture, layered textures (the first image is used), and transmission in physically based materials. Problems ufbx worked around while reading (broken indices, invalid strings) are logged too, one line per kind.

### Checking it

The [ufbx repository's test files](https://github.com/ufbx/ufbx/tree/master/data), several hundred FBX files from 3ds Max, Maya, MotionBuilder, Blender, ZBrush and others across FBX versions, all import. Over them, every node's world transform and every joint's skinning matrix (inverse bind matrix times the joint's world transform) matched ufbx's own evaluation, except two files with sheared hierarchies (see above).

## Images

### Decoding

glTF images are PNG or JPEG files, which fastgltf hands over undecoded; FBX files add TGA, common in game art. [stb_image](https://github.com/nothings/stb) decodes all three, always to 8-bit RGBA: one format keeps the importer and renderer simple, at the cost of memory for images with fewer channels and of precision for 16-bit PNGs. stb_image is not a hardened decoder and should only be given trusted files, which assets in an engine's own projects are.

FBX files exported from game pipelines often use **DDS** files instead: the DirectX texture container, holding GPU block-compressed data with its mip levels already built. Amazon Lumberyard's Bistro is one: its 622 textures are BC1 and BC3 color and BC5 normal maps, 1.4 GB on disk. Expanded to RGBA8 they would take about 7.5 GB, so `DecodeImage` does not decompress DDS files. [dds-ktx](https://github.com/septag/dds-ktx) parses the header (decades of writers describe the same formats in different ways, which is the hard part) and finds each mip level, and the blocks are copied into `ImageData` as they are, with `ImageData::format` saying which format they are in (`ImageFormat`: RGBA8, BC1, BC3, BC4, BC5 or BC7). The GPU decodes blocks as it samples, so the textures stay compressed in GPU memory as well. Uncompressed 8-bit RGBA and BGRA DDS files become RGBA8. Each level is checked against the file's actual size, since a header's claims cannot be trusted.

Blocks are 4x4 texels, and D3D12 requires the full-size level of a block-compressed texture to be a whole number of blocks. Images smaller than that with no further levels (Bistro has 1x1 placeholder normal maps) are a single block either way, and are treated as 4x4. Larger images that are not whole blocks are rejected.

Block-compressed images cannot be changed on the CPU without decompressing them, so they are used with the mip levels their file has (a warning reports a large image with none), and the FBX importer cannot pack separate DDS roughness and metalness images into one. Images from PNG, JPEG and TGA files are compressed by the asset compiler, after the importer (see [Texture compression](AssetSystem.md#texture-compression)).

Images are independent of each other, and decoding plus mip generation dominates import time, so images are processed in parallel with `std::for_each(std::execution::par, ...)`. Image sizes vary a lot within a model, which dynamic scheduling handles well. An exception escaping a parallel algorithm terminates the program, so each image catches its own errors, and the first is rethrown once all are done. Warnings are kept per image too, and logged after the loop in the images' order, from the importing thread, so that they come out in the same order every time and the asset database can hold them back with the rest of the import's messages (see [AssetSystem.md](AssetSystem.md#compiling-in-parallel)). The asset database runs several imports at once on its job pool, so the parallel algorithm's threads run beside the pool's while a model with many images imports.

### Color space

An image file does not say whether its values are colors or data; how it is used does. The importer labels each image by its first use: **sRGB** for base color and emission color images, **linear** for metallic-roughness, normal and occlusion images. The label decides two things:

- the texture format: `RGBA8Srgb` makes the GPU decode texels to linear values as they are sampled, while `RGBA8Unorm` passes them through unchanged (see [Color spaces](Renderer.md#color-spaces));
- how mip levels are averaged, described next.

An image used both ways is very unusual (it would be a mistake in the asset); it is imported in the color space of its first use, with a warning.

### Shared image files

An image that is a file of its own, rather than embedded in the model file, may already be compiled into a texture: in a project, every image file in the Assets folder is a texture source (see [Textures](AssetSystem.md#textures)). Both importers take an optional `FindImageFileTexture`, which they ask about each such file, with the color space its first use needs. If it returns a texture's id, the image becomes a `ModelImage` with that `sharedTexture` and only its name and color space, and is not read or decoded; `SplitModel` then refers the model's materials to the texture instead of making one. Embedded images, and the FBX importer's packed roughness and metalness images (made from two files), are never asked about. Without the function, as in ModelViewer, every image is decoded.

The glTF importer reads external images itself, rather than having fastgltf load them with the rest of the file (`LoadExternalImages`), so that a shared image is not read at all. The question is asked as materials are imported, before decoding, so the importer knows which images to skip; and it is asked through a function, so that the importers do not know about the asset database.

### Mip generation

Each RGBA8 texture without mip levels of its own gets a full mip chain down to 1x1, built on the CPU at import time. Without mips, a texture drawn smaller than its full size is sampled sparsely and shimmers as the camera moves; mips also make sampling more cache friendly. The chain adds a third to the memory.

Each level is a **box filter** of the level above. Three details matter for correct results:

- **Linear space.** sRGB values are not proportional to light, so averaging them directly darkens every mip level: the average of black and white sRGB values is 128, which displays as about 21% of white's brightness instead of 50%. sRGB texels are therefore decoded to linear floats (through a 256-entry table), averaged, and re-encoded. A unit test checks that black and white average to sRGB 188, which is linear 0.5.
- **No accumulated rounding.** Each level is built from the unrounded floating-point level above, not from the rounded bytes, so rounding errors do not compound down the chain.
- **Odd sizes.** Halving an odd size, say 5 to 2, leaves each smaller texel covering two and a half larger ones. Instead of dropping or double counting the leftover texel, each source texel is weighted by how much of it the destination texel covers (`ComputeTaps` in `Image.cpp`). For even sizes this is the familiar average of 2x2 texels.

Colors are averaged **weighted by alpha**. Fully transparent texels in cut-out textures (leaves, fences) often have arbitrary color, commonly black, and a plain average would bleed it into the visible edge, leaving dark fringes at a distance. Weighting by alpha keeps only visible colors. Alpha itself is averaged plainly.

A known limitation remains for alpha-tested (`MASK`) materials: averaging alpha lowers it at the edges of cut-outs, so in small mip levels more texels fall below the cutoff, and foliage thins out and disappears with distance. Coverage-preserving mip generation (rescaling each level's alpha to keep the same fraction above the cutoff) or alpha-to-coverage fixes this, and can be added when it becomes noticeable.

## Drawing a model: ModelViewer

`examples/ModelViewer` imports a model given on the command line and draws it with a camera that orbits it (left drag), pans (right or middle drag) and zooms (mouse wheel). It needs no project: it splits the imported model into assets with `SplitModel` and adds them to an `AssetManager` in memory (`AssetManager::Add`), instantiates the model into a `Scene`, and has the scene renderer load what the scene uses (see [SceneRenderer.md](SceneRenderer.md#assets-on-demand)). This is what the renderer does with the model's assets:

- Each mesh gets one vertex buffer and one 32-bit index buffer, holding all of its submeshes.
- Each image becomes a texture with its mip chain, in the format its `ImageFormat` and color space call for (`RGBA8Srgb` or `BC1Srgb` for an sRGB image, the `Unorm` variants for linear ones; BC4 and BC5 have only `Unorm`, as they hold data). Materials without a base color texture use a 1x1 white texture, so the shader always has one to sample.
- Each material becomes a small device-local constant buffer (its OpenPBR parameters and alpha cutoff) and a descriptor set with its base color, metalness-roughness, occlusion, emission color, normal and specular textures, created once. glTF's default material stands in for submeshes that have none.
- The node hierarchy becomes entities (see [Scene](Scene.md#instantiating-models)), and each frame the renderer gathers a list of draws from them, each with its world matrix and normal matrix.

Several glTF rules affect the pipeline state:

- **Alpha modes.** `OPAQUE` and `MASK` materials are drawn first, in any order, since the depth buffer resolves visibility; `MASK` discards fragments below the cutoff in the shader. `BLEND` materials are drawn afterwards, sorted back to front by the distance of their bounds' centres every frame, with depth testing but no depth writes. Sorting whole submeshes is the standard approximation; it fails where transparent surfaces intersect.
- **Double-sided materials** are drawn without culling, and the fragment shader flips the normal on back faces (`SV_IsFrontFace`) so that both sides are lit.
- **Mirrored transforms.** A node with a negative scale has a transform with a negative determinant, which reverses the winding of every triangle. Such draws cull front faces instead of back faces, and tell the shader, so that double-sided lighting still knows which side is which.
- **Normal matrices.** Normals are transformed by the inverse transpose of each world matrix's 3x3 part, which keeps them perpendicular to surfaces under non-uniform scale. It is passed to the shader as a `Float3x4` (three rows padded to 16 bytes each, `float3x4` in Slang), because a `float3x3` in a constant buffer is 44 bytes and lets the next member pack into the gap after its last row.
- **Zero scale.** Nodes whose transform has a zero determinant (glTF's way of hiding something) are skipped.

That is six pipelines (opaque or blended, times back, front or no culling), created up front with one shared layout.

Surfaces are shaded with OpenPBR's base and specular layers, with normal maps, lit by the model's own lights and by image-based lighting from an HDR environment (or a default sky and sun), with exposure and tone mapping. [Lighting](Lighting.md) describes it.

The [Khronos glTF sample assets](https://github.com/KhronosGroup/glTF-Sample-Assets) are useful for checking the importer. These were used during development, on both Vulkan and D3D12:

| Model | Checks |
|---|---|
| `DamagedHelmet` | A typical single object: GLB container, embedded JPEG/PNG images, a node rotation. |
| `Sponza` | A scene: external `.bin` and 69 image files, 103 submeshes, cut-out foliage, mip mapping on large surfaces. |
| `OrientationTest` | Node rotations from quaternions and from matrices. Each arrow must point at its target. |
| `NegativeScaleTest` | Mirrored transforms and double-sided materials. Every cell must show a green tick. |
| `AlphaBlendModeTest` | Opaque, blended and cut-out materials with several cutoffs. |
| `MeshPrimitiveModes` | Triangle lists, strips and fans (and the warning for points and lines). |

## Tests

`tests/Asset/` covers what can be checked without a GPU:

- `ImageTests.cpp`: mip counts and dimensions, linear-space averaging of sRGB images, fractional weighting for odd sizes, alpha-weighted color, and rejection of undecodable data; DDS files built in memory: BC levels kept as stored, a missing mip count, single-block images padded to 4x4, BGRA swizzled to RGBA8, and rejection of partial blocks and truncated files.
- `GltfImporterTests.cpp`: listing a `.gltf`'s external files (`ListGltfDependencies`); a small glTF file written by the test (with a separate `.bin` buffer) checks indexed and strip primitives, generated flat normals, materials, the node hierarchy and world transforms, and that quaternion and matrix rotations both turn the way glTF specifies; plus files that must fail (missing file, required unknown extension, out-of-range index).
- `FbxImporterTests.cpp`: a small ASCII FBX file written by the test, Z up and in centimetres as 3ds Max writes them, checks the conversion to Y up and metres, triangulation and flipped texture coordinates, a Phong material whose texture (a TGA, given by a path from another machine) is found next to the file or left out when missing, or is shared rather than decoded when the caller has its texture, a two-bone skin (inverse bind matrices that put the mesh back where its node is, and weights sorted and normalised), and a baked animation; plus files that must fail.
