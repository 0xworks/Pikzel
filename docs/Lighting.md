# Lighting and Physically Based Shading

This document describes how surfaces are lit: the lights a model brings with it, the physical units light is measured in, the BRDF that decides how a material reflects light, and how the result is mapped onto the display. `ModelViewer` is where it all comes together; the shading code is in `examples/ModelViewer/Pbr.slang`.

## Pieces

| Piece | Where | Responsibility |
|---|---|---|
| `LightData`, `LightType` | `Asset/ModelData.h` | A punctual light as imported: type, color, photometric intensity, range, cone angles. |
| glTF light import | `Asset/GltfImporter.cpp` | Reads `KHR_lights_punctual` lights and attaches them to nodes. |
| Tangents | `Asset/GltfImporter.cpp` | Reads glTF tangents, or generates them with MikkTSpace for normal-mapped primitives. |
| `Pbr.slang` | `examples/ModelViewer/` | The BRDF, light evaluation, ambient term and tone mapping. No resource bindings, so it can be read on its own. |
| `Model.slang` | `examples/ModelViewer/` | Binds frame and material data, applies the normal map, assembles a `Surface` from material factors and textures, and calls into `Pbr.slang`. |
| `GpuLight`, `SetUpLighting` | `examples/ModelViewer/Main.cpp` | Places lights in world space, packs them for the shader, chooses exposure and ambient light. |

There is no scene renderer yet, so the shading code lives with the example that uses it. It moves into the engine when a second user (the shadow work, or a scene renderer) needs it.

## Lights

A model's lights come from glTF's `KHR_lights_punctual` extension. *Punctual* means each light emits from a single point (point and spot lights) or from a single direction (directional lights). They are not physically possible, since real lights have area, but they are cheap and are what most real-time lighting is built on. Area lights give softer highlights and soft shadows; they can come later.

A light has no transform of its own. It is attached to a node (`NodeData::light`), which places it, and directional and spot lights shine down their node's local **-Z** axis. When the model is drawn, `ToGpuLight()` takes the node's world transform: the translation row is the light's position, and the negated, normalised Z row is its direction. Scaling a node moves a light but, as glTF specifies, does not change its range or intensity.

## Physical units

Light is measured in photometric units, the same ones glTF uses:

| Quantity | Unit | Used for |
|---|---|---|
| Illuminance *E* | lux (lm/m²) | Light arriving at a surface. Directional light intensities. |
| Luminous intensity *I* | candela (lm/sr) | Point and spot light intensities. |
| Luminance *L* | cd/m² (nits) | Light leaving a surface towards the eye, and the ambient sky. |

A point light of intensity *I* produces illuminance *E = I / d²* at distance *d*. That is the inverse-square law: the light spreads over a sphere whose area grows with *d²*. A directional light delivers its illuminance everywhere. A surface reflects luminance *L = BRDF × E × cos θ*, where θ is the angle between the surface normal and the direction to the light.

**Why physical units?** Light values from different sources then mean the same thing. A 100,000 lux sun and an 800 lumen bulb can be in the same scene, and their relative brightness is right without hand tuning. Artists can also look up real-world values. The cost is that scene values span many orders of magnitude, which exposure must deal with.

## Exposure

A white wall in midday sun reflects about 30,000 cd/m². A desk under a lamp reflects perhaps 30. A display shows a fixed range. Like a camera, the renderer applies an **exposure** that scales scene luminance into display values. The engine uses photographic terms, following Lagarde and de Rousiers, [*Moving Frostbite to Physically Based Rendering*](https://seblagarde.wordpress.com/2015/07/14/siggraph-2014-moving-frostbite-to-physically-based-rendering/) (2014):

- **EV100** is an exposure value at ISO 100. It sums up aperture and shutter time in one number. Each step of 1 halves the light reaching the sensor. A sunny day is about EV100 15, and a lit interior about 7.
- The luminance that just saturates the sensor (so it shows as white) is *L_max = 1.2 × 2^EV100*, which comes from the ISO standard for saturation-based sensitivity. The shader multiplies by *exposure = 1 / L_max*.
- An incident light meter, held in the scene, chooses *EV100 = log₂(E × 100 / C)* for the illuminance *E* it measures, with calibration constant *C = 250*. A white diffuse surface under *E* (luminance *E / π*) then shows at about 0.66, below white with room for highlights.

`ModelViewer` acts as that light meter. It estimates the illuminance each light delivers to the scene (directional lights directly, point and spot lights at the scene's radius), takes the brightest, and derives EV100 from it. `--ev100 <value>` overrides the result. This is a one-off choice when the model loads, not automatic exposure: automatic exposure measures the rendered image every frame, and needs an HDR render target to measure.

## The BRDF

A BRDF (bidirectional reflectance distribution function) says how much of the light arriving from one direction a surface reflects towards another. The engine uses the one the glTF specification defines for metallic-roughness materials (glTF 2.0, appendix B). That makes models look as their authors intended, and it is the industry-standard model.

### The material parameters

- **Base color** is the albedo of a dielectric, or the specular color of a metal.
- **Metallic** is 0 for dielectrics (plastics, wood, stone, skin) and 1 for metals. Values in between are only for blending at boundaries, such as rust on iron.
- **Roughness** is perceptual roughness, from 0 (a mirror) to 1 (fully rough).

These map onto the physical properties the BRDF needs:

- **F0**, the reflectance when looking straight at the surface, is 0.04 for every dielectric and the base color for metals. Nearly all dielectrics reflect around 4% head on, which is why the specification fixes the value.
- The **diffuse color** is the base color for dielectrics and black for metals. Light that enters a metal is absorbed, never scattered back out.
- **α = roughness²**. Squaring makes the slider perceptually linear. Roughness is clamped to at least 0.045, because a point light reflected in a perfect mirror is an infinitely small, infinitely bright dot that flickers as it falls between pixels.

### Specular reflection: Cook-Torrance

The surface is modelled as countless microscopic mirror facets. Only the facets whose normal is the **half vector** *H*, halfway between the directions to the light and to the eye, reflect light from the light into the eye:

```
f_specular = D(H) × G(L, V) × F(V, H) / (4 (N·L) (N·V))
```

- **D, the normal distribution**, is how many facets face *H*. The engine uses **GGX**. Its long tail gives highlights the soft glow around a bright core that real materials have. Blinn-Phong's distribution falls off too quickly to show it.
- **G, the masking-shadowing term**, is the fraction of those facets that other facets hide neither from the light nor from the eye. The engine uses Smith's **height-correlated** form (Heitz 2014), which accounts for a high facet being likely to be visible from both directions. The simpler separable form ignores this and darkens rough surfaces slightly.
- **F, the Fresnel term**, is how much light a facet reflects rather than lets in. Schlick's approximation rises from F0 head on to 1 at grazing angles. This is why even rough, dark surfaces look shiny when seen nearly edge-on.

*G* and the denominator are combined into a single **visibility** term, *V = G / (4 (N·L) (N·V))*. It is cheaper, and its closed form avoids the division by zero at grazing angles.

### Diffuse reflection

The engine uses Lambertian diffuse, *diffuse color / π*. The 1/π makes it conserve energy: integrated over the hemisphere, a white surface reflects exactly the light it receives. Following the glTF reference, diffuse is weighted by *(1 − F)*, so light the Fresnel term reflects specularly is not also scattered diffusely.

Burley's "Disney" diffuse adds retro-reflection on rough surfaces. It is a small visual difference for more cost, and is not what glTF specifies.

## Lights in the shader

The CPU packs each light into a 64-byte `GpuLight` (`Light` in `Pbr.slang`). Everything that does not vary per pixel is precomputed: world-space position and direction, color times intensity, `1 / range`, and the spot cone's scale and offset. Up to 16 lights go into a fixed array in the per-frame constant buffer, which is the simplest scheme that works. Scenes with many lights will need them in a structured buffer, culled per screen tile or cluster, so that each pixel only loops over the lights that reach it.

**Range.** Real lights never fall to zero, so a light's influence would never end. glTF lets a light give a range, and recommends a window function that brings it smoothly to zero there. The engine uses the one from Karis, *Real Shading in Unreal Engine 4* (2013):

```
attenuation = saturate(1 − (d / range)⁴)² / d²
```

The distance is kept above 1 cm, so that a surface touching a light does not receive infinite light.

**Spot cones.** The intensity falls from full at the inner cone angle to zero at the outer one. It is interpolated in the *cosine* of the angle from the axis, which the shader already has from a dot product, so no `acos` is needed per pixel. The result is squared for a softer edge. `cosAngle × scale + offset` is precomputed on the CPU, which saves two cosines and a division per pixel.

## Normal mapping

A normal map adds surface detail that the geometry does not have, such as dents, grooves and scratches, by giving a different normal at every texel. Lighting reacts to these normals as if the detail were real. Only the silhouette gives away that the surface is flat.

### Tangent space

The normals are stored relative to the surface, in **tangent space**: z points along the surface normal, x along the **tangent** and y along the **bitangent**, each mapped from [-1, 1] into the 0-1 range of a texture. An unperturbed normal is (0, 0, 1), stored as (0.5, 0.5, 1). That is why normal maps look mostly lilac. Storing normals relative to the surface rather than in object space means one map works wherever the texture is applied, including on deforming (skinned) meshes and on tiled or reused textures.

The tangent and bitangent follow the texture's axes across the surface: the tangent points where texture coordinate *u* increases, and the bitangent points up the image. A vertex stores the tangent as a float4. xyz is the tangent, and w (+1 or -1) gives the bitangent as *cross(normal, tangent) × w*. w is -1 where the texture is mirrored, which artists do a lot to save texture space (the two halves of a symmetric face share one half of the map).

### The frame must match the baker

A normal map is usually baked from a high-detail model onto a low-detail one. The baker stores each normal relative to the tangent frame *it* computed for the low-detail mesh. The renderer must reconstruct exactly the same frame, or the detail comes out subtly wrong: lighting seams along UV seams, and bumps that turn into dents. There are many ways to compute tangents, but nearly every baker (Blender, Substance, xNormal, Marmoset) uses **MikkTSpace**, and glTF requires it when a file has no tangents. The engine therefore uses the reference implementation rather than its own.

Two details make the frame match:

- **In the importer:** MikkTSpace is given texture coordinates with *v* flipped. glTF puts (0, 0) at the top left of an image, while tangent-space normal maps follow the OpenGL convention, in which the bitangent points up the image.
- **In the shader:** MikkTSpace's own recipe is followed. The bitangent is rebuilt per pixel from the interpolated normal and tangent, which are not normalised first, and only the final normal is normalised. The vertex shader does normalise both after transforming them: the inverse transpose shrinks normals where the model matrix stretches tangents, and MikkTSpace's frames are defined for unit vectors.

The two copies of Sponza in common circulation show why the bitangent's sign matters. The older copy stores 23 of its normal maps with the green channel inverted, and most of its tangents with w = -1. The current Khronos copy has those maps' green channels flipped back and the signs of w flipped to match. The two flips cancel, so a renderer that honours w draws the two copies identically. In ModelViewer they differ by one pixel in a million (from JPEG re-encoding). A renderer that ignored w would draw one of them with its bumps inverted.

### Transforms and facing

- **Tangents** lie along the surface, so they transform with the model matrix itself. Normals transform with its inverse transpose.
- **Mirrored transforms** (negative scale) reverse the frame's handedness. The bitangent is rebuilt with a cross product, which does not mirror, so the vertex shader flips w instead.
- **Back faces** of double-sided materials flip the whole frame: normal, tangent and w. The back is lit as a surface in its own right, with its detail mirrored through the surface.

Materials without a normal map are given the white placeholder texture with a normal scale of 0. White decodes to (1, 1, 1), and the zero scale turns that into (0, 0, 1): the unperturbed normal, with no separate shader path.

## Ambient light

Without indirect light, everything facing away from the lights is black. Real indirect light comes from the sky and from light bounced off other surfaces. Image-based lighting (IBL) and global illumination model it properly. Until those exist, the environment is a **hemisphere**: a sky luminance above the horizon blending to a ground luminance below it.

- **Diffuse:** a Lambertian surface under a uniform sky of luminance *L* receives *π L* lux and shows *albedo × L*. The hemisphere is sampled in the normal's direction.
- **Specular:** the hemisphere is sampled in the mirror direction, weighted by how much the specular lobe reflects in total. IBL normally reads that weight from a precomputed table (the "split sum", Karis 2013). Here it comes from Karis's analytic fit of that table (*Physically Based Shading on Mobile*, 2014), which is plenty for an environment this smooth.

Ambient occlusion (from the material's occlusion texture) darkens only ambient light. It describes how much of the environment a point can see, which says nothing about a punctual light: that is what shadows are for.

Ambient luminance is set from the same reference illuminance as exposure: the sky is 6% of it and the ground 2%. Against a 100,000 lux sun that gives a 6,000 cd/m² sky, about right for a clear day. A model lit only by its own small lights is not drowned by a sun-strength sky.

Metals look dark under this ambient light. A smooth metal reflects only its environment, and a two-tone hemisphere is a dull environment to reflect. IBL is what makes metals look like metal.

## Emission

glTF gives emission no physical unit (`KHR_materials_emissive_strength` only allows values above 1). It therefore cannot be exposed like reflected light. It is added *after* exposure, relative to display white, so an emissive factor of 1 shows at full brightness however bright or dark the scene is.

## Tone mapping

Exposed values can still exceed 1: highlights, bright lights, emission. Clipping them turns highlights into flat patches and shifts hues as one channel saturates before the others. A **tone mapper** compresses the range smoothly.

The engine uses Khronos's [PBR Neutral](https://github.com/KhronosGroup/ToneMapping) tone mapper, designed for showing glTF materials faithfully. Below about 0.8, colors pass through almost unchanged, so a material's base color looks like its base color. Only highlights are compressed, desaturating towards white as they approach it. Filmic curves such as ACES add contrast and shift hues across the whole range, which suits a graded game look but misrepresents materials. A game would choose its own curve. For a model viewer, neutral is right.

**Tone mapping is per fragment, for now.** There is no HDR render target yet, so each fragment is tone-mapped before it is written to the sRGB back buffer. For opaque surfaces this gives the same result as a separate pass. For blended surfaces it is subtly wrong, because blending then happens on tone-mapped values rather than on light. An HDR target (16-bit float), with tone mapping as a full-screen pass at the end, fixes that. It is also what bloom, automatic exposure and other post-processing need.

## Checking it

These checks were used during development, on both Vulkan and D3D12:

- **A grid of spheres** (generated, not in the repository), with metalness increasing upwards and roughness increasing to the right, on a ground plane. It shows that highlights spread and dim as roughness rises, that metals take on their base color in reflections and lose diffuse reflection, and that dielectrics keep a white highlight.
- **The same grid with a point light and a spot light**, and no sun. It shows inverse-square falloff, the spot cone's inner and outer edges, light colors, the exposure chosen from the lights, and an emissive sphere at full brightness despite the dim exposure.
- **Sponza**, for a textured scene with metallic-roughness textures and normal maps. Both copies in circulation (the older one and the current Khronos one) must render identically; see [Normal mapping](#normal-mapping).
- **DamagedHelmet**, which has a normal map but no tangents in the file, so its tangents come from MikkTSpace.
- **FlightHelmet**, with several normal-mapped materials on one model.

The Khronos sample assets [`MetalRoughSpheres`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/MetalRoughSpheres), [`LightsPunctualLamp`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/LightsPunctualLamp) and [`NormalTangentMirrorTest`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/NormalTangentMirrorTest) are good further checks. The last is designed to catch exactly the tangent handedness mistakes described above.

## Not yet done

In roughly the order they are likely to come:

- **Shadows.** Every light currently reaches every surface facing it. Cascaded shadow maps for directional lights come next, with plain shadow maps for spot and point lights.
- **An HDR render target** and a separate tone mapping pass (see above).
- **Image-based lighting** in place of the hemisphere, from a prefiltered environment map.
- **Many lights**, culled per tile or cluster.
- **Multiple-scattering energy compensation.** A single-scattering microfacet BRDF loses energy on rough surfaces, because light that bounces between facets more than once is dropped. Rough metals come out slightly too dark. Kulla and Conty (2017) give the standard correction.
- **Specular anti-aliasing.** Small, shiny details shimmer under motion. Filtering roughness by how fast the normal changes across a pixel (Tokuyoshi and Kaplanyan 2019) reduces this.
