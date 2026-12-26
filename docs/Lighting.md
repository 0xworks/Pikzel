# Lighting and Physically Based Shading

This document describes how surfaces are lit: the lights a model brings with it, the physical units light is measured in, the OpenPBR material model and the BRDF that decides how a material reflects light, and how the result is mapped onto the display. The [scene renderer](SceneRenderer.md) is where it all comes together, and `ModelViewer` shows it; the shading code is in `src/Pikzel/Renderer/Shaders/Pbr.slang`.

## Pieces

| Piece | Where | Responsibility |
|---|---|---|
| `LightData`, `LightType` | `Asset/ModelData.h`, `Asset/LightType.h` | A punctual light as imported: type, color, photometric intensity, range, cone angles. |
| glTF light import | `PikzelAssetPipeline/GltfImporter.cpp` | Reads `KHR_lights_punctual` lights and attaches them to nodes. |
| Tangents | `PikzelAssetPipeline/GltfImporter.cpp` | Reads glTF tangents, or generates them with MikkTSpace for primitives with texture coordinates. |
| `MaterialData`, `MaterialAsset` | `Asset/ModelData.h`, `Asset/AssetTypes.h` | A material's OpenPBR parameters, as imported and as compiled. |
| `Pbr.slang` | `Renderer/Shaders/` | The OpenPBR BRDF, light evaluation, image-based lighting and emission. No resource bindings, so it can be read on its own. |
| `ToneMap.slang` | `Renderer/Shaders/` | The tone mapping pass: reads the view's HDR target and writes display values. |
| `Model.slang` | `Renderer/Shaders/` | Binds frame and material data, applies the normal map, assembles a `Surface` from material factors and textures, and calls into `Pbr.slang`. Also samples the shadow map, and has the shadow pass's shaders. |
| `Light` | `Scene/Components/Light.h` | A light in a scene, placed by its entity's world transform. |
| `GpuLight`, `ToGpuLight` | `Renderer/GpuLight.h` | Places lights in world space and packs them for the shader. |
| `SelectLights` | `Renderer/LightSelection.h` | Leaves out lights that reach nothing in view, and chooses which spot and point lights have shadows (see [Choosing lights](#choosing-lights)). |
| `BuildLightClusters` | `Renderer/LightClusters.h` | Lists the lights that reach each part of the view (see [Clustered lighting](#clustered-lighting)). |
| `ComputeExposure`, `ComputeMeteredEv100` | `Renderer/Exposure.h` | Turns a camera's EV100 into the exposure the shader applies, and an illuminance into the EV100 a light meter picks. |
| `ChooseReferenceIlluminance` | `examples/ModelViewer/Main.cpp` | ModelViewer's light meter: chooses what illuminance to expose for. |
| `ChooseShadowLight`, `FitShadowCascades`, `CreateShadowPipeline` | `Renderer/SceneRenderer.cpp` | Chooses the shadow-casting light, fits the shadow cascades to the camera's view of the scene, and renders them each frame. |
| `ChooseLocalShadows` | `Renderer/SceneRenderer.cpp` | Chooses the spot and point lights that cast shadows and sets up the passes that render their maps, each frame. |
| `CreateCubeFaceViewMatrix`, `CreateFrustum`, `IsSphereInFrustum` | `Renderer/Camera.h`, `Renderer/Frustum.h` | The view for each face of a point light's shadow cube, and culling casters against each shadow map's view. |
| `ComputeCascadeSplits`, `FitShadowCascade` | `Renderer/ShadowCascades.h` | Splits the camera's view into cascades and fits a directional light's shadow map to each. |
| `CreateOrthographicMatrix` | `Renderer/Camera.h` | The reversed-Z orthographic projection a directional light's shadow map is rendered with. |
| `HdrImageData` | `Asset/Image.h` | A decoded high dynamic range image. |
| `DecodeHdrImage` | `PikzelAssetPipeline/ImageFile.h` | Decodes Radiance HDR panoramas. |
| `SkyLight` | `Scene/Components/SkyLight.h` | Light from the distant surroundings, also shown as the background: which panorama, or a simple sky, and how bright. |
| `EnvironmentMaps`, `Ibl.slang` | `Renderer/`, `Renderer/Shaders/` | Prepares an environment for image-based lighting with compute shaders. |
| `Skybox.slang` | `Renderer/Shaders/` | Draws the environment behind the scene. |
| `Atmosphere`, `Atmosphere.slang` | `Renderer/`, `Renderer/Shaders/` | A physically based sky, from the sun's light scattered by the atmosphere (see [Atmosphere](#atmosphere)). |

Choosing the exposure is left to the application: the renderer takes an EV100, and ModelViewer acts as the light meter (see below).

## Lights

A model's lights come from glTF's `KHR_lights_punctual` extension. *Punctual* means each light emits from a single point (point and spot lights) or from a single direction (directional lights). They are not physically possible, since real lights have area, but they are cheap and are what most real-time lighting is built on. Area lights give softer highlights and soft shadows; they can come later.

A light has no transform of its own. In a model it is attached to a node (`NodeData::light`), and in a scene to an entity (the `Light` component), which places it; directional and spot lights shine down the local **-Z** axis. Each frame, `ToGpuLight()` takes the entity's world transform: the translation row is the light's position, and the negated, normalised Z row is its direction. Scaling a node moves a light but, as glTF specifies, does not change its range or intensity.

## Physical units

Light is measured in photometric units, the same ones glTF uses:

| Quantity | Unit | Used for |
|---|---|---|
| Illuminance *E* | lux (lm/m²) | Light arriving at a surface. Directional light intensities. |
| Luminous intensity *I* | candela (lm/sr) | Point and spot light intensities. |
| Luminance *L* | cd/m² (nits) | Light leaving a surface towards the eye, and light from the environment. |

A point light of intensity *I* produces illuminance *E = I / d²* at distance *d*. That is the inverse-square law: the light spreads over a sphere whose area grows with *d²*. A directional light delivers its illuminance everywhere. A surface reflects luminance *L = BRDF × E × cos θ*, where θ is the angle between the surface normal and the direction to the light.

**Why physical units?** Light values from different sources then mean the same thing. A 100,000 lux sun and an 800 lumen bulb can be in the same scene, and their relative brightness is right without hand tuning. Artists can also look up real-world values. The cost is that scene values span many orders of magnitude, which exposure must deal with.

## Exposure

A white wall in midday sun reflects about 30,000 cd/m². A desk under a lamp reflects perhaps 30. A display shows a fixed range. Like a camera, the renderer applies an **exposure** that scales scene luminance into display values. The engine uses photographic terms, following Lagarde and de Rousiers, [*Moving Frostbite to Physically Based Rendering*](https://seblagarde.wordpress.com/2015/07/14/siggraph-2014-moving-frostbite-to-physically-based-rendering/) (2014):

- **EV100** is an exposure value at ISO 100. It sums up aperture and shutter time in one number. Each step of 1 halves the light reaching the sensor. A sunny day is about EV100 15, and a lit interior about 7.
- The luminance that just saturates the sensor (so it shows as white) is *L_max = 1.2 × 2^EV100*, which comes from the ISO standard for saturation-based sensitivity. The shader multiplies by *exposure = 1 / L_max*.
- An incident light meter, held in the scene, chooses *EV100 = log₂(E × 100 / C)* for the illuminance *E* it measures, with calibration constant *C = 250*. A white diffuse surface under *E* (luminance *E / π*) then shows at about 0.66, below white with room for highlights.

`ModelViewer` acts as that light meter. It estimates the illuminance each light delivers to the scene (directional lights directly, point and spot lights at the scene's radius, an HDR environment from above, see [Image-based lighting](#image-based-lighting)), takes the brightest, and derives EV100 from it. `--ev100 <value>` overrides the result. This is a one-off choice when the model loads.

### Automatic exposure

A camera can instead choose its exposure from what it sees, every frame, and adapt as that changes, as the eye does walking from sunlight into a tunnel (`Camera::IsAutoExposureEnabled`, and `AutoExposure` in `Renderer/AutoExposure.h`). Where a light meter reads the light falling on the scene, this is a reflected-light meter: it reads the rendered image.

1. **Measure.** After the view's surfaces are drawn, and before bloom (which would spread the sun's light into its neighbours), a compute pass (`ExposureHistogram.slang`) sorts every pixel of the HDR target into a histogram of log₂ luminance: 256 bins from 2⁻²⁴ to 2¹⁶, about a sixth of a stop each, covering everything a half float can hold. Each group of 16 × 16 pixels builds its own histogram in group shared memory and adds it to the shared one once, so that hundreds of thousands of threads do not contend for the same few counters.
2. **Read back.** The histogram (1 KB) is copied into a buffer the CPU can read, one per frame in flight. When that slot comes round again, the swap chain has already waited for the GPU to finish it, so reading it costs no stall. The measurement is two or three frames old, which adaptation over seconds hides.
3. **Average.** The mean of the log luminance of the pixels between the 10th and 90th percentiles (`ComputeHistogramMeanLog2`). Averaging logarithms gives the geometric mean, which is what the eye and meters respond to: one pixel a thousand times brighter does not outweigh 999 ordinary ones. The percentiles leave out what should not move the exposure: black backgrounds and deep shadow at one end, the sun, highlights and lamps at the other. That is the reason for a histogram rather than the simpler average of the image's smallest mip: an average cannot leave out the sun.
4. **Meter.** The image is pre-exposed (see [Tone mapping](#tone-mapping)), so the exposure that frame was drawn with is divided out to get the scene's average luminance *L*. A reflected-light meter chooses *EV100 = log₂(L × 100 / K)*, with the ISO standard's *K = 12.5*, which shows the average at about 0.1 before tone mapping. A sunlit landscape averaging about 4,000 cd/m² gets EV100 15, the value manual exposure defaults to. The camera's compensation is subtracted (positive brightens), and the result is clamped to its range, so a night scene is not brightened into day.
5. **Adapt.** The exposure moves towards that target exponentially, the remaining gap shrinking by *e^(−speed × Δt)*, at 3 per second towards brighter light and 1 per second towards darkness, since the eye adapts to light faster than to dark. Being exponential in time, the result does not depend on the frame rate. Time is real time, so a camera still adapts while a game is paused, as an eye would.

**Why the CPU does steps 3 to 5.** Most engines do the whole thing on the GPU, writing the exposure into a buffer the surface shaders read. Reading back keeps the exposure an ordinary number: it stays in the frame constants where every shader already reads it, the editor can show it, and the averaging and adaptation are plain C++ that unit tests exercise directly. The costs are a tiny copy per view per frame and a measurement a few frames old.

**Its state belongs to the caller.** The renderer remembers nothing about a view between frames, since a view is whatever the caller asks for each frame. So the adapted exposure and the readback buffers live in an `AutoExposure` that the caller keeps, one per camera that adapts, and gives to the view (`SceneView::autoExposure`). The editor's viewport keeps one for its main view and one for the camera preview, and resets each when the camera it looks through changes: the first measurement after a reset is taken at once rather than adapted to, so a cut to another camera, or opening a scene, does not fade in from the old exposure. Until there is a measurement, the camera's manual EV100 is used.

The first measurement can be trusted because the histogram spans all of half precision: however wrong the starting exposure, every pixel lands in a bin of its own rather than piling up at an end.

## The BRDF

A BRDF (bidirectional reflectance distribution function) says how much of the light arriving from one direction a surface reflects towards another. The engine's materials follow [OpenPBR Surface](https://academysoftwarefoundation.github.io/OpenPBR/) (v1.1.2), the material model maintained by the Academy Software Foundation alongside MaterialX, which succeeds Autodesk Standard Surface and Adobe Standard Material. Its specification documents every parameter and how the layers combine, and explicitly allows real-time approximations of its lobes. The engine keeps OpenPBR's parameters and their meaning exactly, and approximates the lobes with the standard real-time techniques described below. Of OpenPBR's layers it implements the base and its specular interface (with anisotropy and an iridescent thin film), transmission through the base (refraction and absorption, without dispersion), the coat and the fuzz, with emission and geometry; subsurface and volume scattering come later (see [OpenPbrPlan](OpenPbrPlan.md)). glTF's metallic-roughness model is a subset of what is implemented, so imported models keep their look (see [AssetImport](AssetImport.md#materials-and-textures) for the mapping).

### The material parameters

`MaterialData` (`Asset/ModelData.h`) describes each parameter, its range and its default. In brief:

- **Base.** `base_color` is the albedo of a dielectric and the head-on reflectance of a metal. `base_metalness` is 0 for dielectrics (plastics, wood, stone, skin) and 1 for metals; values in between are for blending at boundaries, such as rust on iron. `base_weight` scales the diffuse color and a metal's color. `base_diffuse_roughness` roughens the diffuse reflection (see [Diffuse reflection](#diffuse-reflection)).
- **Specular.** `specular_roughness` is perceptual roughness, from 0 (a mirror) to 1 (fully rough). `specular_ior` is a dielectric's index of refraction. `specular_weight` scales a dielectric's head-on reflectance and a metal's whole reflection. `specular_color` tints a dielectric's reflection, and a metal's reflection near grazing angles. `specular_roughness_anisotropy` stretches the highlight along `geometry_tangent` (see [Anisotropy](#anisotropy)).
- **Thin film.** `thin_film_weight` covers the base with an iridescent film `thin_film_thickness` micrometres thick, of index `thin_film_ior` (see [Thin film](#thin-film)).
- **Coat.** `coat_weight` covers the surface with a clear or tinted layer, with its own `coat_roughness`, `coat_ior` and normal. `coat_color` tints what is seen through it, and `coat_darkening` scales how much it darkens the base (see [Coat](#coat)).
- **Fuzz.** `fuzz_weight` covers everything with a layer of fibres or dust, of color `fuzz_color` and roughness `fuzz_roughness` (see [Fuzz](#fuzz)).
- **Transmission.** `transmission_weight` makes that fraction of the dielectric's body transmissive, like glass or water, rather than diffuse. `transmission_color` is the color light has after travelling `transmission_depth` metres inside, or a plain tint when the depth is 0 (see [Transmission](#transmission)).
- **Emission.** `emission_luminance`, in nits, times `emission_color` (see [Emission](#emission)).
- **Geometry.** `geometry_opacity` is used as the alpha mode says (blended, cut out or ignored), and the normal map perturbs `geometry_normal`; a second normal map gives `geometry_coat_normal`. `geometry_tangent` is the mesh's tangent turned by the material's tangent rotation (and by an anisotropy texture's direction, where there is one). `geometry_thin_walled` makes a transmissive surface a thin shell, such as a soap bubble or a window pane modelled as one face: light crosses it unbent and is tinted rather than absorbed over a distance.

These map onto the physical properties the BRDF needs:

- **F0**, the reflectance when looking straight at the surface. For a dielectric it follows from the index of refraction (see [The dielectric: specular by IOR](#the-dielectric-specular-by-ior)): 4% at OpenPBR's and glTF's default of 1.5. For a metal it is the base color, times the base weight.
- **F90**, the reflectance at grazing angles, is 1, except for a dielectric whose specular weight is below 1.
- The **diffuse color** is the base color times the base weight, for the dielectric only. Light that enters a metal is absorbed, never scattered back out.
- **α = roughness²**. Squaring makes the slider perceptually linear, and OpenPBR defines α the same way. Roughness is clamped to at least 0.045, because a point light reflected in a perfect mirror is an infinitely small, infinitely bright dot that flickers as it falls between pixels.

### How the lobes combine

OpenPBR's base is a mix, by metalness, of two materials: a metal, which is a specular lobe alone, and a dielectric, which is a glossy specular interface over a diffuse body. The interface and the body are combined by **albedo scaling**, the layering rule the specification recommends:

```
f_dielectric = specular_color × f_dielectric_specular + (1 − E_dielectric(v)) × f_diffuse
f_base       = lerp(f_dielectric, f_metal_specular, base_metalness)
```

*E_dielectric(v)* is the specular lobe's **directional albedo** towards the eye: the fraction of the light arriving from all directions that it reflects towards *v*. That light never enters the surface, so the diffuse lobe is scaled down by it, and energy is conserved without simulating light bouncing between the two. The rule is not reciprocal (swapping light and eye changes it), which does not matter when rendering with lights and environment maps. The albedo comes from the split-sum lookup table that environment lighting already uses (see [Specular: the split-sum approximation](#specular-the-split-sum-approximation)), looked up once per pixel, and includes multiply scattered light (see [Multiple scattering](#multiple-scattering)), so that a white dielectric reflects all the light it receives. It is untinted: OpenPBR's `specular_color` tints only the reflection seen from above, not the light that passes through the interface into the body.

The coat and the fuzz each wrap what is below them in the same way, *f_top + (1 − E_top) × f_below*, with their weight as the fraction of the surface they cover. The whole stack, from the bottom up, is:

```
f_dielectric = specular_color × f_dielectric_specular + (1 − E_dielectric(v)) × f_diffuse
f_base       = lerp(f_dielectric, f_metal_specular, base_metalness)
f_coated     = C × f_coat + lerp(1, T_coat² (1 − E_coat(v)), C) × darkening × f_base
f_surface    = F × f_fuzz + (1 − F × E_fuzz(v)) × f_coated
```

with *C* = `coat_weight`, *F* = `fuzz_weight`, *T_coat²* the coat's absorption on the light's way in and out, and *darkening* as described under [Coat](#coat). Transmission replaces part of the diffuse body, `f_diffuse` becoming `lerp(f_diffuse, f_transmission, transmission_weight)`; what it lets through comes from behind the surface rather than from the lights, so it is added separately (see [Transmission](#transmission)). The thin film is not a layer of its own: it changes the base's Fresnel terms. Anisotropy changes the shape of the base's lobes. The fuzz scales what is below it by its untinted albedo: its color tints its own reflection, but the light it lets through is not tinted, as the specification asks.

`EvaluateReflectance` in `Pbr.slang` is this stack, for one light direction, and `ShadeEnvironment` is the same stack for environment light. Each lobe is a function of its own with its albedo beside it (`EvaluateDielectricSpecular` and `GetDielectricSpecularAlbedo`, `EvaluateCoat` and `GetCoatAlbedo`, `EvaluateFuzzLobe` and `GetFuzzAlbedo`, and so on).

**The lobes are pure functions.** Each takes only directions and parameters already resolved: colors, roughnesses, indices of refraction, the normal and tangent frame, and any albedo it needs, passed in. None samples a texture, reads the split-sum table or an environment map, or touches a constant buffer. `Model.slang` samples the material's textures into a `Surface`, and the table lookups and environment lighting at the end of `Pbr.slang` hold the approximations only a rasteriser needs: the split-sum table, the prefiltered environment, the bent reflection vector for anisotropy. The reason is that the same lobes should serve a path tracer, as a reference renderer to check the rasteriser against. It would call them from ray tracing shaders, with sampling and pdf functions written beside each evaluate function, and compute albedos its own way. The white furnace test already uses them like that (see [Checking it](#checking-it)).

**Optional layers and their cost.** A material says which optional parts it uses (coat, fuzz, anisotropy, thin film, transmission) in a bit mask in its constants, set by `GetMaterialFeatures` (`Renderer/GpuAssets.h`) for each part whose weight is above 0. The shader skips each part behind a branch on its bit, and does not sample its textures; the renderer does not even load them. Because every pixel of a draw has the same material, the branch goes the same way across the whole draw, and the GPU never diverges on it. A material that uses none of the layers pays for five tests of a constant and nothing more in instructions. The cost it cannot avoid is in registers: the GPU allocates registers for a shader's worst path, so the layers' code can lower how many pixels run at once even for materials that skip it. This has not been measured. Shader permutations (one compiled shader per combination of features) would remove it, at the cost of more pipelines and compile time; the plan was to start with branches and add permutations only if profiling shows the need.

**Textures few materials have.** The same mask says whether a material has an emission, specular weight, specular color or occlusion texture, and the shader skips the lookup of one it does not have, rather than read a white placeholder. It also says when occlusion is packed with roughness and metalness in one texture, as glTF's channels allow: that texture is then read once for all three. The image is the same either way. Base color, normal, and roughness and metalness are always read, as nearly every material has them.

This replaces glTF's rule, which weights the diffuse lobe by *(1 − F(V·H))* for each light and does not weight it at all for environment light. The difference is small: dielectric diffuse is about 4% darker head-on than before, more towards grazing angles, under every kind of light, where glTF's rule let a white surface reflect more light than it received from the environment.

### Specular reflection: Cook-Torrance

Both specular lobes are Cook-Torrance microfacet models. The surface is modelled as countless microscopic mirror facets. Only the facets whose normal is the **half vector** *H*, halfway between the directions to the light and to the eye, reflect light from the light into the eye:

```
f_specular = D(H) × G(L, V) × F(V, H) / (4 (N·L) (N·V))
```

- **D, the normal distribution**, is how many facets face *H*. The engine uses **GGX**, which OpenPBR specifies. Its long tail gives highlights the soft glow around a bright core that real materials have. Blinn-Phong's distribution falls off too quickly to show it.
- **G, the masking-shadowing term**, is the fraction of those facets that other facets hide neither from the light nor from the eye. The engine uses Smith's **height-correlated** form (Heitz 2014), which accounts for a high facet being likely to be visible from both directions. The simpler separable form ignores this and darkens rough surfaces slightly.
- **F, the Fresnel term**, is how much light a facet reflects rather than lets in. It is all that differs between the dielectric and the metal.

*G* and the denominator are combined into a single **visibility** term, *V = G / (4 (N·L) (N·V))*. It is cheaper, and its closed form avoids the division by zero at grazing angles.

### The dielectric: specular by IOR

Fresnel's equations give a dielectric's head-on reflectance from the ratio of the indices of refraction on the two sides, *η = specular_ior / 1* for a surface in air:

```
F0 = ((η − 1) / (η + 1))²
```

An index of 1.5 gives the 4% that nearly every dielectric reflects (water, 1.33, gives 2%; diamond, 2.42, gives 17%). An index below 1, for a surface less dense than its surroundings such as an air bubble in water, gives the same F0 as its inverse; the total internal reflection it would show at grazing angles is not modelled.

The angular curve is Schlick's approximation, rising from F0 head-on to F90 at grazing angles, *F0 + (F90 − F0)(1 − V·H)⁵*. This is why even rough, dark surfaces look shiny when seen nearly edge-on.

**Specular weight.** OpenPBR defines `specular_weight` as scaling F0 through an *effective* index of refraction, so that the whole Fresnel curve follows, limited so that the scaled F0 cannot exceed 1. A weight of 0 makes the index match the surroundings, which then reflect nothing at any angle. The engine takes *F0 = min(weight × F0, 1)*, and lowers F90 to the weight when it is below 1: Schlick's curve with F0 alone would leave a full-strength reflection at grazing angles when the weight is 0, which the true Fresnel curve for an index near 1 does not have. At the default index of refraction this gives exactly the reflection `KHR_materials_specular` gives for its specular factor, so imported materials are unchanged.

**Specular color** multiplies the dielectric's reflection, at every angle. The specification calls it unphysical away from white: it is an artist's control, for cloth or skin whose shine has been painted, and for materials converted from older specular workflows. Both weight and color come from textures as well as values: the weight from the alpha channel of one texture, the color from the RGB channels of another (often the same image). The renderer binds them as two texture slots rather than packing them into one image at import, which would need an image-combining step in the glTF importer for a saving of one descriptor.

FBX Phong materials' specular color maps (`SpecularColor`) are imported as specular color textures; see [AssetImport](AssetImport.md#materials-and-textures).

### The metal: F82-tint Fresnel

A metal's reflectance is colored and changes with angle in a way two colors describe well: the head-on reflectance, `base_color`, and a tint near grazing angles, `specular_color`, where real metals such as gold and copper turn paler or shift in hue. Schlick's curve goes from F0 straight to white. Real metals dip below it near 82° before rising to 1.

OpenPBR uses the **F82-tint** model (Hoffman, [*Fresnel Equations Considered Harmful*](https://renderwonk.com/publications/mam2019/), 2019; Kutz et al., *Novel aspects of the Adobe Standard Material*, 2021). It keeps Schlick's curve and subtracts a bump, *μ (1 − μ)⁶*, which is zero head-on and at grazing angles and peaks near 82°, sized so that the reflectance at *μ̄ = cos 82° ≈ 1/7* is Schlick's times the tint:

```
F(μ) = Schlick(μ) − μ (1 − μ)⁶ / (μ̄ (1 − μ̄)⁶) × Schlick(μ̄) × (1 − specular_color)
f_metal = specular_weight × F(V·H) × D × V
```

With a white `specular_color` the bump vanishes and this is exactly Schlick's Fresnel, so metals without an edge tint, which includes every imported glTF metal, look as they did. The tint can only darken the edge, never brighten it beyond Schlick's curve. The metal's albedo, for environment light and multiple scattering, needs the bump's integral as well as Schlick's, so the split-sum table has a third channel for it.

### Diffuse reflection

At `base_diffuse_roughness` 0 the diffuse lobe is Lambertian, *diffuse color / π*: equally bright from every direction. The 1/π makes it conserve energy: integrated over the hemisphere, a white surface reflects exactly the light it receives.

Above 0 it is OpenPBR's **energy-preserving Oren–Nayar** model (EON; Portsmouth, Kutz and Hill, [*EON: A practical energy-preserving rough diffuse BRDF*](https://arxiv.org/abs/2410.18026), 2024). Oren and Nayar modelled a rough diffuse surface as V-shaped grooves, each Lambertian. Seen from the light's side, the grooves facing the eye are lit, so the surface back-scatters and looks flatter, with little darkening towards its silhouette: the look of clay, plaster, concrete, and the full moon, which is as bright at its edge as in its middle. EON has two parts:

```
f_ss = ρ/π × A × (1 + r × s/t)
f_ms = ρ_ms/π × (1 − E_F(N·L)) (1 − E_F(N·V)) / (1 − ⟨E_F⟩)
```

- *f_ss* is Fujii's form of Oren–Nayar, light that scatters once between the grooves. *r* is the diffuse roughness, *s = L·V − (N·L)(N·V)* measures how far light and eye are on the same side, *1/t* is *1/max(N·L, N·V)* when *s > 0* and 1 otherwise, and *A = 1 / (1 + (1/2 − 2/(3π)) r)*.
- *f_ms* puts back the light *f_ss* loses to interreflection between grooves, shaped by what *f_ss* misses in each direction. *E_F* is *f_ss*'s directional albedo for a white surface, for which the engine uses the paper's polynomial fit (accurate to 0.1%, and without the exact form's arccosine and its singularity at grazing angles), and *⟨E_F⟩* is its average over the hemisphere, which has a closed form. *ρ_ms = ρ² ⟨E_F⟩ / (1 − ρ (1 − ⟨E_F⟩))* is the color of light that has bounced several times, more saturated than *ρ*, as each bounce multiplies by it again.

For a white surface the two add up to a directional albedo of exactly 1: unlike Oren and Nayar's original model, EON neither loses nor gains energy, which is what lets it sit under the specular interface. Its albedo, *ρ E_F + ρ_ms (1 − E_F)*, is analytic too. At roughness 0 EON reduces to Lambert, and the shader then takes Lambert exactly, so materials without diffuse roughness, which includes every imported glTF material, are unchanged.

For environment light, the irradiance cube is multiplied by EON's albedo towards the eye instead of by the diffuse color. In a uniform environment this is exact: by reciprocity, the light a surface reflects towards the eye is its directional albedo times the incoming radiance. Elsewhere it is an approximation that keeps EON's flatter look towards the silhouette but not its back-scattering towards a bright part of the environment. The specification gives no environment-light form; the EON paper's linearly transformed cosine fit is for importance sampling in a path tracer.

Burley's "Disney" diffuse also adds retro-reflection on rough surfaces, but is not energy-preserving and is not what OpenPBR specifies.

### Multiple scattering

The Cook-Torrance BRDF counts light that leaves one facet straight towards the eye. On a rough surface, much of the light a facet reflects hits another facet before it escapes, and the BRDF drops it: it models **single scattering** only. A surface whose facets reflect everything should reflect all the light it receives at any roughness. With single scattering it reflects less as it gets rougher, so rough metals come out too dark and too grey.

How much light single scattering keeps is already in the split-sum lookup table (see [Specular: the split-sum approximation](#specular-the-split-sum-approximation)). The table integrates the specular BRDF over the hemisphere as *F0 × A + F90 × B*. For facets that reflect everything (F0 = F90 = 1), Fresnel is 1 at every angle, so *A + B* is single scattering's **directional albedo** *E_ss*, the fraction of light reflected for this view direction and roughness. The missing *1 − E_ss* is the light that bounced more than once.

The engine adds it back with Turquin's compensation ([*Practical multiple scattering compensation for microfacet models*](https://blog.selfshadow.com/publications/turquin/ms_comp_final.pdf), 2019), assuming the multiply scattered light leaves in roughly the same shape as the single-scattered light:

```
f_specular × (1 + F0 × (1 / E_ss − 1))
```

- For facets that reflect everything this is *f_specular / E_ss*, which restores the lost light: in a white furnace (a perfectly reflecting sphere under uniform white light), the sphere should all but disappear into the background at every roughness, where single scattering left rough spheres visibly darker. "All but", because the lookup table and the prefiltered environment are themselves approximations.
- Facets that reflect only F0 lose part of the light at each extra bounce, so the gain is smaller and tinted by F0. Rough gold becomes brighter and more saturated, as real rough metals look.
- Smooth surfaces have *E_ss* close to 1, so they barely change. Rough dielectrics change little, as their F0 is small.

Each specular lobe is compensated with its own F0: the dielectric's from its index of refraction, the metal's from its color. The factors depend only on the surface and the view direction, so `Model.slang` looks the table up once per pixel for the base (`LookUpBaseAlbedo`) and once for the coat (`LookUpCoatAlbedo`), and `PrepareSurfaceView` computes the factors and the albedos for layering, which environment lighting and every punctual light then share. The coat's lobe is compensated in the same way as the base's, with its own F0. Using the same factors for both keeps a surface lit both ways consistent.

The alternatives:

- **Fdez-Agüera** (*A Multiple-Scattering Microfacet Model for Real-Time Image-based Lighting*, 2019) treats the extra bounces in environment lighting as diffuse light, lit by the irradiance cube. It is as cheap, but has no direct-light counterpart with the same assumption, so the two kinds of light would disagree slightly.
- **Kulla and Conty** (*Revisiting Physically Based Shading at Imageworks*, 2017) model the extra lobe more accurately, but need further precomputed tables of average albedo for little visible difference in real time.

### Anisotropy

Brushed and machined metals have grooves running one way, so their facets tilt more across the grooves than along them, and highlights stretch into streaks across the grooves. GGX describes this with two roughnesses, *α_t* along the tangent and *α_b* along the bitangent. OpenPBR derives them from `specular_roughness` *r* and `specular_roughness_anisotropy` *a*:

```
α_t = r² √(2 / (1 + (1 − a)²)),    α_b = (1 − a) α_t
```

which keeps *α_t² + α_b² = 2r⁴*: the average roughness stays the same whatever the anisotropy. For punctual lights, the base's specular lobes use the anisotropic GGX distribution and its height-correlated Smith visibility, in the form Filament uses.

The prefiltered environment and the split-sum table are isotropic, so environment light needs approximations. The reflection is looked up along a **bent reflection vector** (McAuley's approximation, as in Filament and Unreal): the normal is bent towards the direction across the grooves, so the reflection swings along the streak as the view moves. The bend is scaled down for smooth surfaces, where the stretch is too small to see. The lobe's albedo, for layering and multiple scattering, is the table's at the average roughness *r*. The white furnace test measures what that costs: for a white metal of roughness 0.5 and anisotropy 0.8, within 1% from most views, but 2.6% too bright seen at *N·V* = 0.25 along the tangent. The alphas' geometric mean and the alpha along the view were tried as the table's roughness instead, and were worse elsewhere.

The tangent is `geometry_tangent`: the mesh's tangent (MikkTSpace, generated at import for every mesh with texture coordinates), turned about the normal by the material's tangent rotation, and, where the material has an anisotropy texture (from `KHR_materials_anisotropy`), by the direction in the texture's red and green channels, whose blue channel scales the anisotropy. It is made perpendicular to the normal-mapped normal, so the frame stays orthonormal on a bumpy surface.

### Thin film

A transparent film about a wavelength thick, such as a soap bubble, oil on water or the oxide on heated metal, reflects light from its top and its bottom, and the two reflections interfere: some wavelengths add up and others cancel, depending on the film's thickness and the angle. OpenPBR recommends **Belcour and Barla** ([*A Practical Extension to Microfacet Theory for the Modeling of Varying Iridescence*](https://belcour.github.io/blog/research/publication/2017/05/01/brdf-thin-film.html), 2017), which replaces the Fresnel term of the interface the film lies on. It sums the light bouncing inside the film as a series (two terms are enough), and integrates each term against the eye's color matching functions analytically, so that one evaluation gives an RGB color rather than a spectrum. The engine uses the Khronos glTF sample renderer's implementation, as `KHR_materials_iridescence` describes it, in `FresnelThinFilm`. Its approximations: Schlick's Fresnel at each interface; the substrate's index of refraction recovered from its F0, ignoring a metal's extinction; and colors computed in XYZ and converted to linear Rec.709, clamped at 0.

The film's weight blends between the Fresnel term with and without the film. Under a coat, the medium above the film is the coat rather than air, by the coat's weight. For the dielectric, the film's term is scaled by F90, so that a specular weight below 1 dims it too.

A lobe's albedo with a film cannot come from the split-sum table as it is, since the film's Fresnel term is not of Schlick's form. The engine finds the Schlick curve, rising to 1 at grazing angles, that passes through the film's reflectance towards the eye at *N·V*, and takes that curve's albedo from the table (`GetThinFilmEquivalentF0`). That is exact for a smooth surface. Taking the film's reflectance towards the eye as the albedo at every angle, the obvious alternative, lost 9% of the light at *N·V* = 0.25 in the white furnace test; with the equivalent curve, the loss is under 0.3%.

### Coat

A coat is a layer of clear or tinted dielectric over the base: varnish, lacquer, a car's clear coat. Its surface is a GGX lobe of its own, with `coat_roughness`, an index of refraction `coat_ior` and its own normal, so a smooth coat can lie over a bumpy base. Its albedo comes from the split-sum table, looked up at its own *N·V* and roughness, and it has its own multiple scattering compensation. Light its surface does not reflect passes through it to the base and back, and on the way:

- **It is absorbed.** `coat_color` is the coat's transmittance squared, seen head-on: light that crosses it in and out comes out tinted by `coat_color`. At an angle the path through the coat is longer, so the tint deepens towards grazing: light refracted into the coat at cosine *μ_t* is tinted by *T^(1/μ_t)* on each pass, with *T = √coat_color*. For punctual lights the path in is along the light and the path out along the view; for the environment both are taken to be the view's, as they are exactly for the base's mirror reflection. The coat's own reflection is not tinted.
- **It is darkened.** Light the base reflects partly reflects back down off the underside of the coat, returns to the base and is absorbed again, which darkens and saturates the base, as varnish deepens the color of wood. OpenPBR's recommended approximation sums the bounces: the base is scaled by *Δ = (1 − K) / (1 − E_b K)*, where *E_b* is the base's albedo and *K* the fraction reflected back down: from the coat's Fresnel term towards the eye for a smooth base, and from the coat's average internal reflectance, mostly total internal reflection, for a rough one (d'Eon's fit for the average Fresnel reflectance), blended by the base's roughness. A white base is not darkened at all, since it absorbs nothing. `coat_darkening` scales the effect from none (0) to physical (1). Models imported from glTF and FBX set it to 0, because the tools that make them show coats without it.
- **It is blurred.** The base's roughness is widened by the coat's, as the specification recommends: each microfacet distribution is treated as a Gaussian in slope space with variance *r⁴*, and passing through the coat twice adds twice its variance: *r_base' = lerp(r_base, min(1, r_base⁴ + 2 r_coat⁴)^¼, C)*.
- **The base meets the coat, not the air.** The base dielectric's index of refraction becomes the ratio of its index to the coat's, which reflects less: a coat of the same index hides the base's reflection entirely. Where the coat is denser than the base, the ratio is inverted, as the specification recommends (following Kutz et al. 2021), rather than showing a spurious ring of total internal reflection. The metal's F82-tint Fresnel is defined against air and is left unchanged, which makes coated metals slightly brighter than they should be.

Emission lies under the coat, so it is tinted by the coat's absorption on its one pass out.

OpenPBR also has coat anisotropy, with its own tangent. The engine does not have it yet: glTF's `KHR_materials_clearcoat` has no anisotropy to import, and it would double the anisotropic code for a rare look.

### Fuzz

The fuzz is a layer of fibres or dust on top of everything: velvet, felt, peach skin, a dusty shelf. OpenPBR models it as a thin volume of fibre-like flakes that absorbs nothing, and recommends the model of **Zeltner, Burley and Chiang** ([*Practical Multiple-Scattering Sheen Using Linearly Transformed Cosines*](https://tizianzeltner.com/projects/Zeltner2022Practical/), 2022). They simulated light scattering in such a volume and fitted the result with its albedo towards the eye, *E_fuzz(μ_o, roughness)*, and a lobe shaped like the reflection, *D*, as a **linearly transformed cosine**: a cosine lobe distorted by a matrix into the shape needed, which still integrates to 1. So

```
f_fuzz × cos = fuzz_color × E_fuzz(μ_o) × D(l)
```

whose albedo is exactly *fuzz_color × E_fuzz*, as albedo scaling needs. The paper tabulates its fits; the engine uses the authors' rational fits to those tables, as MaterialX implements them, which need no texture at all. The plan had been to generate a table of *E_fuzz* beside the split-sum table, but the closed form is cheaper to evaluate than a lookup, and exact to the fit. `fuzz_roughness` runs from fibres standing up, with a sharp sheen at the silhouette, to round dust, with a broad soft glow.

The fuzz settles on whatever is below it, so its normal is the coat's where there is a coat and the base's where there is not, blended by the coat's weight. For environment light, its albedo multiplies the irradiance around that normal: its lobe is broad, so the cosine-weighted irradiance stands in for its shape. That loses the brighter rim of a low-roughness sheen against a bright sky behind the surface, but keeps the energy right.

glTF's `KHR_materials_sheen` uses a different model (Estevez and Kulla's "Charlie" sheen), with a color and no weight, so the importer turns it into fuzz approximately (see [AssetImport](AssetImport.md#materials)).

### Transmission

Glass, water and gems let light through rather than scattering it back out. In OpenPBR, transmission is a third choice for the dielectric's body, beside the diffuse slab and subsurface scattering: `transmission_weight` of the body is transmissive. The interface above it, the specular lobe, is unchanged, so light it reflects is never transmitted, and the rest carries on into the object, refracted by Snell's law with the interface's index of refraction, and blurred by its roughness. Metals transmit nothing.

**What a rasteriser can do.** A ray tracer follows the refracted ray through the object and out the far side. A rasteriser shading one pixel of one surface knows neither where the ray leaves nor what it then hits. The engine does what real-time renderers generally do, and what glTF's `KHR_materials_volume` was designed for:

1. The opaque scene and the sky are drawn first and copied, with a chain of progressively blurrier levels (see [Scene colour](SceneRenderer.md#scene-colour)).
2. The ray is assumed to leave the object at a fixed distance along the refracted direction, the material's **thickness** (an engine setting, not an OpenPBR parameter, in metres in the mesh's own space, scaled by the model matrix along the normal). That exit point is projected onto the screen, and the copy is read there (`SampleTransmission` in `Model.slang`). A **thin-walled** surface has no thickness: the copy is read at the pixel's own position, unbent.
3. A rough surface reads a blurrier level. The level is the Khronos sample viewer's heuristic, `log2(width) × roughness × clamp(2 × ior − 2, 0, 1)`, clamped to the chain: each level is twice as blurred as the one before, so the level grows with the logarithm of the blur's width, and an index near 1 barely bends light, so it barely blurs it.
4. What is read is absorbed by the medium and weighted by what the layers above let through, then added to the reflected light.

The weight, `EvaluateTransmissionWeight` in `Pbr.slang`, is the diffuse lobe's: the transmission weight, times *(1 − base_metalness)*, times *(1 − E_dielectric(v))*, the light the interface does not reflect; then the coat's absorption (once, on the way out) and the fraction it does not reflect, and the fuzz's, as for the rest of the base. One part differs: under a coat, the base's reflection is darkened, because the coat's underside reflects part of it back down (see [Coat](#coat)). A diffuse body absorbs that light. A transmissive one sends it on through, so the transmitted part takes all the light its interface does not return to the eye, *1 − E_dielectric(v) × darkening*. Without that, a white glass under a coat lost 7% of the light at grazing angles in the white furnace test.

**Absorption** follows the Beer–Lambert law. Light travelling a distance *d* through a medium with extinction coefficient *σ* keeps *exp(−σ d)* of itself, per channel. OpenPBR defines *σ* through the color light has at depth *D* = `transmission_depth`: *exp(−σ D)* = `transmission_color`, so the transmittance after any distance is

```
T(d) = transmission_color ^ (d / D)
```

which is 1 at *d* = 0 and `transmission_color` at *d* = *D*: a thin sliver of tinted glass is nearly clear, a thick block deeply colored (`EvaluateTransmissionAbsorption`). The distance is the thickness the refraction used. With a depth of 0, and for thin-walled surfaces, which have no distance to absorb over, the color is a plain tint. A channel of 0 is clamped just above it, so the power stays finite.

**Lengths are in metres.** OpenPBR's specification says that a length with no unit given is in centimetres; the engine keeps `transmission_depth`, like every other length, in metres, in `.pkmat` files as in the shader, so a value from the specification's examples is divided by 100. glTF's lengths are already in metres.

**Drawing order.** A transmissive material is drawn after the copy, with the blended surfaces, back to front, so that what is behind it is in the copy. Unless it is also blended, it writes depth, so a double-sided glass object hides its own far side, as the Khronos sample viewer does; blended surfaces behind it, drawn before it, are not in the copy, so it covers them. It casts no shadow: a glass pane that blocked the sun entirely would look wrong, and a coloured, partial shadow needs a shadow map that stores transmittance. Both are described in [Scene colour](SceneRenderer.md#scene-colour).

**What is approximated.** Each of these follows from refracting through a copy of the screen:

- **One interface, a fixed thickness.** The exit interface is ignored, so a solid glass ball bends light once, like a thick lens, rather than twice: it shows a shrunken view of what is behind its middle, where a real ball shows an inverted one. The thickness is a constant (or a texture), not the real distance through the mesh.
- **Nothing behind other transparent surfaces,** nothing off screen, and things in front can leak in when the offset is large (see [Scene colour](SceneRenderer.md#scene-colour)).
- **No punctual lights through the surface.** A light behind the glass is seen through it only if it is in the copy (the sky, an emissive surface); the highlight a light makes on the far side of a rough pane is left out.
- **The blur ignores the distance to the background** and the lobe's anisotropy: a rough pane blurs a distant view no more than a near one.
- **No dispersion** (`transmission_dispersion_*`) and no scattering inside the medium (`transmission_scatter*`).

## Lights in the shader

The CPU packs each light into a 64-byte `GpuLight` (`Light` in `Pbr.slang`). Everything that does not vary per pixel is precomputed: world-space position and direction, color times intensity, `1 / range`, and the spot cone's scale and offset. Every light that reaches something in view goes into a structured buffer, which grows as needed, and each pixel loops over those that reach the part of the view it is in (see [Clustered lighting](#clustered-lighting)).

**Range.** Real lights never fall to zero, so a light's influence would never end. glTF lets a light give a range, and recommends a window function that brings it smoothly to zero there. The engine uses the one from Karis, *Real Shading in Unreal Engine 4* (2013):

```
attenuation = saturate(1 − (d / range)⁴)² / d²
```

The distance is kept above 1 cm, so that a surface touching a light does not receive infinite light.

**Spot cones.** The intensity falls from full at the inner cone angle to zero at the outer one. It is interpolated in the *cosine* of the angle from the axis, which the shader already has from a dot product, so no `acos` is needed per pixel. The result is squared for a softer edge. `cosAngle × scale + offset` is precomputed on the CPU, which saves two cosines and a division per pixel.

### Choosing lights

Each view works out which of the scene's lights to use, and which of those have shadow maps, of which there are only a few (`SelectLights`, in `Renderer/LightSelection.h`):

1. **Leave out lights that reach nothing in view.** A point light reaches a sphere of its range, and a spot light a cone, which is tested by the sphere around it. This costs the image nothing, and saves the light's shadow passes, so it is done however few lights there are. A light with no range reaches everything and is always kept, so give lights a range where possible.
2. **Take directional lights first.** They light the whole view.
3. **Rank the rest by `intensity / distance²`**, with the distance from the camera. This is not the light arriving at the camera, which would be zero for a street lamp whose range stops short of the viewer, but an estimate of how much of the image the light accounts for. What it gives a surface at distance h falls as 1/h², and the area it spreads over grows as h², so the two cancel; seen from the camera, that area shrinks with the square of the distance. The distance counts as at least 1 m, so that a faint glow beside the camera does not outrank everything.

All of them are used, and the first four spot and four point lights have shadow maps.

**Holding steady.** Two lights with about the same effect would keep taking each other's shadow map as the camera sways, and their shadows would flicker. So a light that had one last frame counts for a quarter more than it has, and gives it up only to one that is clearly better. The renderer remembers each view's choice for this (`LightHistory`).

**What it does not do.** The ranking does not know about walls, so a lamp in the next room counts as much as one in this one. And with more than four lights of a type in sight, some have no shadows, until the camera is near enough.

**Fading.** A shadow that came or went in a single frame would catch the eye. So a light's shadow fades in over half a second once it has a map. When another light should have the map, the first keeps it until its own shadow has faded out, and only then does the other take it: there is no map to spare for both, and a map is only ever drawn with its own light. A swap therefore takes a second, and if the first light's effect grows again meanwhile, its shadow fades back in from where it had got to. In the shader, the light is multiplied by `lerp(1, shadow, shadowWeight)`.

The alternative to timing the fade is to make it follow the light's effect, so that a shadow is fainter the nearer its light is to losing its map. That needs no memory, but a camera standing where two lights are about equal would leave both with half a shadow for as long as it stood there.

A light that has just come into view, in range and direction, has its shadow at once if a map is free, since nobody has seen the scene without it. In the first frame that is every light, so no scene starts with its shadows fading in. A cut to another camera is the same if the caller says so (`SceneView::isCameraCut`), which the player and the editor's viewport do when the camera changes. A light that leaves the view gives up its map at once, as nobody would see it fade.

### Clustered lighting

A forward renderer lights a surface as it draws it, so its shader must be given the lights. Looping over all of them at every pixel costs pixels × lights, although most lamps have a short range and light a small part of the image. So each view is divided into **clusters**, and each cluster has a list of the lights that reach it (Olsson, Billeter and Assarsson 2012, *Clustered Deferred and Forward Shading*). A pixel finds its cluster and loops over that list (`FindLightCluster` in `Model.slang`). `Renderer/LightClusters.h` builds the lists.

**The grid** is 16 columns by 9 rows on screen, by 24 slices of depth. A column or row covers more of the scene the further away it is, so the slices grow with distance too, each deeper than the last by the same factor. A point's slice then follows from the logarithm of its depth: `slice = log2(depth) × scale + bias`. The projection has no far plane to end the slices at, so each view fits them to the depths its lights reach. The first slice is apart from the others: it holds everything nearer than any light reaches.

**Filling it.** The lights and clusters are compared in view space. Each cluster gets a box, and a light whose sphere of range touches the box goes on its list. A spot light must also have its cone touch the sphere around the box, which keeps a street lamp out of the clusters above and behind it. Each test can say yes to a light that just misses, which costs a little time, but never no to one that reaches, which would cut a block out of its light. A unit test checks that with 120,000 random points in random views, and another test draws an image with clusters and with every light at every pixel, and compares them.

**Lights that reach everywhere** (directional lights, and spot and point lights with no range) would be on every list. They go first in the buffer instead, and every pixel loops over them before its list. Hundreds of lights with no range are therefore as slow as without clusters: give lights a range.

**Limits.** The buffers grow to fit, so there is no fixed number of lights. There is a ceiling of about 4 million entries in the lists of one view (16 MB), so that a mistake in a scene cannot use up the GPU's memory. It takes over a thousand lights that each fill the whole view to reach it. The lights with the least effect are then left out, whole rather than from some clusters, and the renderer warns once.

**Why clusters, rather than tiles.** A tile sees everything from the camera to the horizon, so its list holds the lights of every depth along it: looking down a street of lamps, nearly all of them. Dividing by depth too keeps the lists short, and needs no depth buffer, so transparent surfaces, which are not in one, are lit in the same way. Deferred shading would also avoid the lights × pixels loop, but it stores every surface's parameters in textures first, which OpenPBR's many layers, transparency and multisampling all make harder.

**Why on the CPU.** The lists are built each frame by ordinary C++ that can be stepped through and tested without a GPU. That took 0.06 ms for a street of 39 lamps, and 0.6 ms for 339 lamps with a range of 10 m, in a release build. At 2560x1440 with 4 samples on an RTX 5090, the opaque pass of the street took 0.10 ms, against 0.57 ms with every light at every pixel, and with 339 lamps 0.37 ms against 4.3 ms. In a city scene with only a sun, finding a cluster with nothing in its list took the pass from 0.19 ms to 0.20 ms. Engines with thousands of lights build the lists in a compute shader, and that would be the next step if a scene ever needed it.

**Seeing it.** The viewport's *Light clusters* button (`SceneView::isLightClusterViewEnabled`, or `--show-light-clusters` in `ModelViewer`) colours each surface by the number of lights on its cluster's list: black for none, then blue, green, yellow, and red for 16 or more. Lights that reach everywhere are not counted. Red over a wide area means that ranges are longer than they need be.

## Shadows

Without shadows, every light reaches every surface that faces it, however much is in the way. The scene renderer shadows one light, the brightest directional light, with a **shadow map**: the scene's depth rendered from the light's point of view. While shading, a point is moved into the light's view and compared with the depth stored there. If the map holds something nearer to the light, the point is in shadow. The renderer features this uses (depth-only passes, depth bias, comparison samplers, border addressing, the transitions) are described in [Renderer](Renderer.md#depth-only-passes-and-sampled-depth).

The brightest directional light casts shadows from cascaded maps that follow the camera. Up to four spot lights and four point lights, those of each with the most effect on the view, cast shadows too (see [Spot and point lights](#spot-and-point-lights)). The sun in an HDR panorama casts none: lit only by a panorama, a model has no shadows.

A directional light is infinitely far away and its rays are parallel, so it sees the scene through an **orthographic** projection: a box aligned with the light's direction, in which size does not change with distance (`CreateOrthographicMatrix`). As with the camera's projection, depth is reversed (1 near the light, 0 far away), but here it is linear in distance, and the far plane is finite.

### Cascades

The simplest shadow map is one box around the whole scene. Its texels are then spread evenly over everything, but the camera does not see everything evenly: nearby surfaces cover many pixels and distant ones few. Near the camera a texel covers a block of pixels and shadow edges turn into stairs; far away several texels fall into one pixel and are wasted. One 4096 × 4096 map around Sponza gives about 1 cm per texel everywhere, which looks blocky as soon as the camera comes close.

**Cascaded shadow maps** (Zhang et al. 2006, "parallel-split shadow maps"; Dimitrov 2007) split the camera's view into ranges of distance, the cascades, and give each its own map. Each map covers only its slice of the view, so the near cascades, covering small slices, get small texels. The scene renderer uses four cascades of 2048 × 2048 by default (lower [quality presets](SceneRenderer.md#quality-presets) use fewer or smaller ones): the same 64 MB as the single 4096 map, but with texels a few millimetres across close to the camera. `--show-cascades` tints each cascade (red, green, blue, yellow from near to far) to show where they fall.

**Splitting the view.** If each cascade's far distance is a fixed multiple of its near distance (a logarithmic split), texels look about the same size on screen at every distance, which is the ideal. In practice the near plane is very close to the camera, and a purely logarithmic split gives the first cascades slivers of space with nothing in them. A uniform split has the opposite fault. `ComputeCascadeSplits` blends the two (Zhang's "practical split"), with a weight of 0.75 towards the logarithmic one.

The range being split is where the model can be: from where its bounding box begins along the view direction to where it ends, recomputed each frame. Fitting the range to the scene gives the most resolution whether the camera is inside the model or far away. The bounding box rather than the sphere matters for flat or long models: looking down on Sponza, the sphere reaches far above the roof, and the nearest cascades would cover empty air. Even the box is loose: from above, the nearest cascade still mostly covers air over the roof. Reading the nearest and farthest visible depths back from the depth buffer would fit the range exactly ("sample distribution shadow maps", Lauritzen et al. 2011), at the cost of a GPU reduction and a frame of latency.

`SceneView::maxShadowDistance` limits the range to a fixed distance from the camera, as games with large worlds usually do. Shadows fade out over the last fifth of it, and surfaces beyond are lit as if nothing were in the light's way. The cascades then cover less, so the shadows that remain are sharper, and the near cascades have fewer casters. The cost is distant buildings lit where they should be in shade. There is no limit by default; the Low [quality preset](SceneRenderer.md#quality-presets) sets 100 m.

**Fitting each cascade.** `FitShadowCascade` places each cascade's box around the bounding sphere of its slice of the view frustum, not tightly around the slice. A tight fit would change size and shape as the camera turns, and every change moves the texel grid over the scene, which makes shadow edges crawl and shimmer. A sphere looks the same from every direction, so the box's size depends only on the slice's distances. Two more steps keep it still:

- The box's centre is **snapped to whole texels** across the light's view. When the camera moves, the map then moves by whole texels, so each caster is rasterised onto the same grid every frame and its shadow's edges stay put.
- The radius is **rounded up** to one of eight steps per doubling. The slice's distances change whenever the camera moves towards or away from the model, and each change would otherwise rescale the map; rounding keeps it fixed until the change is large.

Along the light's direction the box reaches back past the slice to include the whole model, since a caster can be far outside the camera's view, between the slice and the sun.

**Choosing a cascade.** While shading, each point is looked up in the first cascade whose far distance is beyond the point's distance along the camera's view direction (`SelectCascade`). Each cascade's map covers a sphere around its slice, so the point is always inside it. Where one cascade hands over to the next, the texel size jumps several times over, and so does the softness of any shadow edge crossing the boundary. The boundary moves with the camera, so an unhidden seam slides across the scene. The renderer hides it by blending: over the last 10% of each cascade's range, the point is looked up in that cascade and the next, and the results fade from one to the other. Only pixels in these bands pay for the second lookup. One detail matters: the next cascade's map surrounds its own slice of the view, and near the corners of the view it may not reach back into the band. `SampleShadowCascade` therefore checks that the point, with the filter's footprint around it, lands inside the map, and when it does not, the current cascade is used alone. The last cascade does not fade out unless there is a shadow distance, since the cascades otherwise end where the scene does and anything there still needs its shadows.

How much blending shows depends on the view. In the Sponza views checked so far, edges were already close enough in softness on both sides that the seam was hard to see without blending; it matters more where neighbouring cascades differ more, such as a near cascade covering only a few metres. Dithering between the two cascades instead (one lookup, chosen at random per pixel) is cheaper, but its noise needs temporal anti-aliasing to smooth it, which the engine does not have.

**Cost.** Each cascade is a pass of its own, so without culling every caster would be drawn four times. A directional light's rays are parallel, so a caster outside a cascade's box, across the light's view, cannot shadow anything inside it, and neither can one beyond the box's far end. `IsSphereInShadowCascade` tests each draw's bounding sphere against the box, and the shadow pass skips the draws that fail, which loses no shadows. How much it saves depends on the scene. Looking at Sponza from outside, the whole model is in every cascade and nothing is skipped. From inside, about a third of the shadow draws go (275 of 412 close up, 248 from above the roof): the near cascades skip most draws, but many of Sponza's submeshes are large, some spanning the whole building, so the far cascades keep almost all of them. A scene made of many smaller objects gains more. The maps are rendered every frame: the cascades follow the camera, so they must be rendered again whenever it moves. That also exercises the transitions a shadow map goes through each frame: `ShaderResource` → `DepthAttachment` before rendering it, which waits for the previous frame's shaders to stop reading it, and back afterwards.

### Spot and point lights

A spot or point light is at a point, so it sees the scene in perspective rather than through a box. A **spot light** needs one perspective view, along its axis and wide enough for its outer cone: a 1024 × 1024 layer of a texture array, one layer per light. A perspective projection spreads its texels ever more thinly towards 90 degrees from its axis and cannot reach it, so cones wider than 80 degrees from the axis are shadowed only within 80. A **point light** shines in every direction, so it needs six 90 degree views, one along each axis: the faces of a cube map, 512 × 512 each, one cube per light in a cube map array. The shader looks a cube up by the direction from the light, and the GPU picks the face.

Both use the engine's reversed-Z perspective projection, with the far plane at infinity, so the depth stored is `near / distance along the view axis`. For a point light that axis is the direction's largest component, which is also how the GPU picks the face, so `SamplePointShadow` computes the depth to compare with as `near / max(|x|, |y|, |z|)` from the direction alone, without the faces' matrices.

**Cube face orientation.** The GPU lays out each cube face as seen from inside the cube, and that layout is left-handed: on the +X face, for example, texture u runs towards −Z. A right-handed camera looking down +X has +Z on its right, the mirror image. `CreateCubeFaceViewMatrix` therefore mirrors view-space x, so that each face is rendered exactly as the GPU will sample it, and the cube can be looked up with the world-space direction as it is. Like any mirroring transform it reverses every triangle's winding, so the cube's passes cull front faces where they would otherwise cull back faces, the same swap the renderer makes for mirrored nodes. A unit test checks every face against the GPU's lookup rules, which is much easier than debugging a wrong face from a picture.

**Rendered every frame.** What a map holds depends only on its light and the scene, not the camera, so in a static scene it could be rendered once, for as long as the light keeps it. The scene renderer renders them every frame anyway, because it does not know what has moved: with no record of changes, re-rendering is the only way to be sure the maps are current. The cost is up to 28 extra depth passes per frame, kept down by culling (below). Engines with many lights usually update a few lights' maps per frame, or cache the static part of the scene and render only moving objects on top; both need to know what moved, and can be added when profiling shows the passes matter. See [SceneRenderer](SceneRenderer.md#local-shadow-maps).

**Culling.** Each pass draws only casters inside its view (`IsSphereInFrustum`, against planes that `CreateFrustum` reads straight out of the view's view-projection matrix, once per pass) and within the light's range, if it has one. A cube face sees only a sixth of the space around the light, so most casters are skipped from most faces: in the shadow test scene, 45 draws instead of 104.

**Normal offset.** A perspective map's texels grow with distance from the light, so the normal offset grows with it: 1.5 texels at the point's distance from the light, scaled by `1 − N·L` (with the same floor) as for the cascades.

**Lights inside geometry.** The near plane is a thousandth of the model's size from the light. Anything nearer casts no shadow, but anything beyond does, including a lamp's own glass or housing modelled around its light, which would then shadow everything. glTF has no way to mark a mesh as casting no shadow, so a lamp modelled that way will look wrong; the engine will need such a flag once scenes are authored for it.

### The shadow pass

Each shadow map is rendered in a depth-only pass of its own: each cascade into its own layer of one texture array (see [Renderer](Renderer.md#compute-and-barriers)), each spot light into a layer of another, each point light's cube face into a layer of a cube map array. (see [Renderer](Renderer.md#compute-and-barriers)), in a depth-only pass of its own. It draws opaque and alpha-tested surfaces with depth-only pipelines and the same culling as the main pass. Opaque materials need no fragment shader, since the rasteriser produces depth by itself. Alpha-tested materials (glTF's `MASK` mode) have one that discards their transparent texels, so that the gaps between leaves or in a chain-link fence let light through. Blended surfaces cast no shadow: a partly transparent surface should let part of the light through, which a single depth per texel cannot express.

The material descriptor sets are shared with the main pass. The shadow pipelines declare the same material set layout, so the same sets bind to both. The frame set is different: it holds only the pass's view-projection matrix (`ShadowPassConstants`), one set per cascade or local light pass. The main pass's frame set includes the shadow map for sampling, and a texture cannot be sampled in the pass that renders into it.

### Shadow acne and the normal offset

A shadow map texel stores one depth for a patch of surface. Seen from the camera, part of that patch lies slightly behind the stored depth and so shadows itself, in a pattern of stripes or dots: **shadow acne**. The cure is to bias the comparison in the surface's favour, and the scene renderer uses two biases that cover each other's weaknesses:

- **Slope-scaled depth bias** in the shadow pipelines pushes the depths they write away from the light, in proportion to how steeply the surface's depth changes across a texel. A surface facing the light gets almost none, one at a grazing angle much more. The constant part of the bias is left at zero: with a 32-bit float depth buffer its unit is the smallest representable step, far too small to matter.
- **Normal offset** (Holbein 2011) moves the point being shaded out along its surface normal before it is looked up, by up to 1.5 texels of the point's cascade, scaled by `1 − N·L` so that faces turned towards the light move least, but never by less than a quarter of that. A face square to the light gets no help from the depth bias (its slope term is zero there, and there is no constant term), and a curved mesh's facets lean slightly from its smooth normals, so with no offset at all they shadow themselves in blotches the shape of the facets. At grazing angles a single texel spans a long run of depth, and a depth bias big enough to cover it detaches shadows from the objects casting them ("peter panning"). A sideways move of about a texel fixes the same acne without that.

The offset uses the interpolated vertex normal, not the normal-mapped one. Normal maps change the shading, not the geometry the shadow map recorded.

### Soft edges: percentage-closer filtering

A single comparison per pixel gives blocky shadow edges, since each shadow map texel lights or shadows a whole block of pixels. **Percentage-closer filtering** (PCF; Reeves, Salesin and Cook 1987) compares the point with several texels around it and averages the results. The comparison sampler already compares the four nearest texels and blends them bilinearly; `FilterShadowMap` adds a 3 × 3 grid of such lookups, one texel apart, which softens edges over about four texels. For a cube, `SamplePointShadow` lays the grid out across the face, in the two axes other than the largest; near a face's edge the grid reaches onto the next face, which the GPU handles, though the depth compared there is still the one for the first face. It averages the comparison *results*, never the depths: across a shadow edge an averaged depth belongs to neither the caster nor the receiver.

PCF softens edges by a fixed amount. Real shadows are sharp near their caster and softer further away, because the sun is not a point. Percentage-closer soft shadows (PCSS) estimate that spread from the distance to the caster, and are a natural next step.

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
- **Without tangents:** a mesh with no texture coordinates has zero tangents, so a normal map assigned to it has no frame and is ignored. Decoding it anyway would give z times the vertex normal, and z is 0 wherever a texel's x and y reach unit length, so normalising would give NaN: a speck that the HDR clamp turns into the brightest value the target holds and bloom into a glowing dot.

Only x and y are read from a normal map; the shader rebuilds z as sqrt(1 - x² - y²). A tangent-space normal has unit length and points out of the surface, so z carries no information of its own, and two-channel normal maps (BC5, which DDS assets usually use) rely on that: they spend all their bits on x and y. Rebuilding z for every normal map keeps one code path. For an RGB map it gives the same normal wherever the stored one is unit length, and a slightly flatter one in heavily filtered mip levels, whose averaged normals are shorter.

The two copies of Sponza in common circulation show why the bitangent's sign matters. The older copy stores 23 of its normal maps with the green channel inverted, and most of its tangents with w = -1. The current Khronos copy has those maps' green channels flipped back and the signs of w flipped to match. The two flips cancel, so a renderer that honours w draws the two copies identically. In ModelViewer they differ by one pixel in a million (from JPEG re-encoding). A renderer that ignored w would draw one of them with its bumps inverted.

### Transforms and facing

- **Tangents** lie along the surface, so they transform with the model matrix itself. Normals transform with its inverse transpose.
- **Mirrored transforms** (negative scale) reverse the frame's handedness. The bitangent is rebuilt with a cross product, which does not mirror, so the vertex shader flips w instead.
- **Back faces** of double-sided materials flip the whole frame: normal, tangent and w. The back is lit as a surface in its own right, with its detail mirrored through the surface.

Materials without a normal map are given the white placeholder texture with a normal scale of 0. White decodes to (1, 1, 1), and the zero scale turns that into (0, 0, 1): the unperturbed normal, with no separate shader path.

## Image-based lighting

Without light from the surroundings, everything facing away from the lights is black, and a smooth metal, which reflects nothing but its surroundings, looks black too. Real surfaces are lit from every direction: by the sky, and by light bounced off everything around them. **Image-based lighting** (IBL) captures that as an **environment**, the light arriving at a point from every direction, and lights surfaces with it. It is the standard way real-time renderers handle distant surroundings. Nearby bounced light (global illumination) is a separate problem; shadowing of the environment is handled, approximately, by ambient occlusion (see [Ambient occlusion](#ambient-occlusion)).

### Where the environment comes from

A scene's environment is an entity with a `SkyLight` component (see [SceneRenderer.md](SceneRenderer.md#sky-light)). It is one of:

- **An HDR panorama**, an `.hdr` file in the project compiled into an `EnvironmentAsset` (or, in ModelViewer, given with `--environment <file.hdr>`): a Radiance HDR image in equirectangular projection (longitude across, latitude down, like a world map). Its centre is straight ahead (-Z), its top straight up, and right in the image is to the right, so it is not mirrored. HDR images store linear light without an upper limit, which is what lets a reflected sun be thousands of times brighter than a reflected wall. `DecodeHdrImage()` (`Asset/Image.h`) reads them with stb_image.
- **An atmosphere** when there is no panorama and the sky's type is Atmosphere: the sky Earth's atmosphere makes from the scene's sun (see [Atmosphere](#atmosphere)). Its maps are made from the atmosphere's sky-view table, smaller than a panorama's, and made again whenever the sun moves (see [Lighting surfaces](#lighting-surfaces)).
- **A simple sky** when there is no panorama and the type is Gradient: the sky color above the horizon blending into the ground color below it. The defaults, with the default intensity of 6,000 cd/m², are about right for a clear day under a 100,000 lux sun (the sky is 6% and the ground 2% of the sun's illuminance). ModelViewer, which adds a sun to a model without lights, sets the intensity to 6% of the brightest light's illuminance instead, so a model lit only by small lights of its own is not drowned in a sun-strength sky.

The component's **intensity** is the luminance, in cd/m², of a value of 1, in the panorama or the sky colors. Most downloadable HDRIs, including Poly Haven's, are not calibrated to absolute units, so their scale is arbitrary, and the intensity is how a panorama is made to match the scene's own lights. A panorama whose sky is around 1 suits the default intensity under a sun. ModelViewer instead sets it to 1, taking the texels as luminance, and exposes for the panorama: its light meter measures the illuminance the panorama delivers to an upward-facing surface (integrating *L cos θ* over the upper half of the panorama, weighting each texel by the solid angle it covers) and treats it like any other light.

The maps below hold the environment's relative values, and the intensity scales them as they are read, so changing it does not mean preparing the maps again. Likewise the entity's rotation: the maps are made in the environment's own space, and directions are turned into that space before each lookup.

### Precomputation

Lighting a pixel with an environment means integrating the environment times the BRDF over the hemisphere around the normal, far too slow per pixel. Most of it is precomputed when the environment loads, by compute shaders (`src/Pikzel/Renderer/Shaders/Ibl.slang`, run by `Renderer/EnvironmentMaps.cpp` through `GraphicsDevice::RunCommands`). It takes about a quarter of a second:

1. **Environment cube** (512² per face, full mip chain). A cube map stores everything seen from a point as six square faces, and is sampled by direction with filtering across face edges. The panorama is resampled into it, and each mip level is the 2x2 average of the level above, one compute pass per level.
2. **Specular cube** (256², 6 levels). See below.
3. **Irradiance cube** (32²). See below.
4. **BRDF lookup table** (128²). See below.

All are 16-bit float (RGBA16Float): enough range (up to 65504) and precision (about 3 significant digits) for light, at half the memory of 32-bit floats. The very core of a sun in a panorama can exceed 65504, so values are clamped to it.

### Specular: the split-sum approximation

The light a glossy surface reflects is the environment seen through the BRDF's specular lobe. **The split-sum approximation** (Karis, [*Real Shading in Unreal Engine 4*](https://cdn2.unrealengine.com/Resources/files/2013SiggraphPresentationsNotes-26915738.pdf), 2013) splits that integral into a product of two integrals that can each be precomputed:

```
∫ L(l) f(l, v) cos θ dl  ≈  [ ∫ L(l) D(l) cos θ dl / ∫ D(l) cos θ dl ]  ×  ∫ f(l, v) cos θ dl
       (per pixel)           (prefiltered environment: direction, roughness)   (BRDF table: N·V, roughness)
```

The first factor is the environment averaged over the specular lobe. Assuming the lobe is seen head on (*v = n*), it depends only on the reflection direction and roughness, so it is stored in a cube with **one mip level per roughness**: a mirror in level 0, fully rough in the last. Rougher reflections are blurrier and need fewer texels, which mip levels provide naturally. Shading reads level *roughness × (levels − 1)*, and the sampler interpolates between levels. The assumption *v = n* loses the way reflections stretch at grazing angles, the approximation's main visible cost.

Narrow lobes (roughness below about 0.4) are computed by **GGX importance sampling**: 512 half vectors are drawn with the density of the GGX distribution, using the Hammersley sequence (evenly spread points, so few samples are needed), and each is reflected into a light direction. Bright, small features such as the sun would still turn into scattered dots ("fireflies") with so few samples. **Filtered importance sampling** (Colbert and Křivánek, 2007) fixes that: a sample stands for a patch of about *1 / (N × pdf)* steradians, so it is read from the environment mip level whose texels are that size, averaging the patch instead of picking one point.

Wide lobes (roughness 0.4 and up) are instead **summed exactly** over the environment's 32² level, like irradiance below, with each texel weighted by *D(h) × N·L* × its solid angle: the same weights the sampling converges to. Sampling fails on wide lobes under a sun, for the reason given below, and rough metals came out mottled. Summing narrow lobes the same way would need a much finer level: the 0.2 roughness level summed over a 128² level is ten billion texture reads. They do not need it, since their samples are packed closely enough that many land on the sun.

The second factor is the BRDF integrated over the hemisphere for a white environment. Schlick's Fresnel term, *F0 (1 − (1 − V·H)⁵) + F90 (1 − V·H)⁵*, splits it into *F0 × A + F90 × B*, where *A* and *B* depend only on *N·V* and roughness. A third integral, *C*, of the F82-tint bump *μ (1 − μ)⁶* (see [The metal: F82-tint Fresnel](#the-metal-f82-tint-fresnel)), gives a metal's albedo as *F0 × A + B − k × C*, where *k* is the bump's size. All three are stored in a 2D **BRDF lookup table**, in red, green and blue, computed once by integrating with 1024 GGX samples per texel. It does not depend on the environment at all. The same table gives each specular lobe's directional albedo for layering and multiple scattering.

### Diffuse: irradiance

A Lambertian surface reflects *albedo / π* times its **irradiance**: the light arriving over the hemisphere around its normal, weighted by *cos θ*. That depends only on the normal, and varies so smoothly with it that a 32² cube is enough. The cube stores *irradiance / π*, so shading only multiplies by albedo.

Each texel is computed **exactly**, not by sampling: it visits every texel of the environment's 32² level (6144 of them) and sums each one's radiance × *cos θ* × the solid angle it covers. A cube texel at point *p* on the face plane covers *(2 / size)² / |p|³* steradians, so texels near a face's corners count about a fifth as much as those at its centre. Because every mip level is the box-filtered average of the one above, the 32² level keeps all the light of the panorama, a sun included; summing it moves the sun no more than a texel's width (about 3°), which the broad cosine lobe cannot show.

Sampling looks like the natural choice, and an earlier version used 1024 cosine-distributed samples with filtered importance sampling, as wide specular lobes did too. It fails on outdoor skies. A clear sun can be ten thousand times brighter than the sky while covering a ten-thousandth of it, so it supplies most of the irradiance on the sunny side, yet only a few samples land on it. How many, and with what filter weights, changes from texel to texel, so the irradiance cube came out blotchy, plainly visible on white diffuse surfaces (and the specular cube on rough metals). More samples only made the blotches smaller, since filtered importance sampling then reads a sharper level. The exact sums add about 170 ms at load time on a fast GPU.

Spherical harmonics are the other common way to store irradiance: nine coefficients instead of a cube, cheaper to store and evaluate, but harder to explain and slightly blurrier. They are computed by the same kind of sum over environment texels.

### Shading

`ShadeEnvironment()` in `Pbr.slang` does three texture reads per pixel:

- **diffuse** = (1 − *E_dielectric*) × diffuse albedo towards the eye × irradiance cube(*n*), for the dielectric. The diffuse albedo is the diffuse color for Lambertian diffuse, and EON's directional albedo for rough diffuse (see [Diffuse reflection](#diffuse-reflection));
- **specular** = specular cube(*reflect(−v, n)*, level from roughness) × each lobe's directional albedo from the lookup table at (*N·V*, roughness): *F0 × A + F90 × B* for the dielectric, times its specular color, and the F82-tint albedo for the metal, mixed by metalness. Each is scaled up to add back multiply scattered light (see [Multiple scattering](#multiple-scattering));
- for an anisotropic material, the specular cube is looked up along the bent reflection vector (see [Anisotropy](#anisotropy));
- a coat adds its own reflection, the specular cube along the reflection about the coat's normal at the coat's roughness, times its albedo, and absorbs and darkens what is below (see [Coat](#coat));
- a fuzz adds its albedo times the irradiance around its normal, and scales what is below by one minus its untinted albedo (see [Fuzz](#fuzz));
- the diffuse lobes' irradiance is multiplied by the diffuse occlusion, and the reflections by the specular occlusion (see [Ambient occlusion](#ambient-occlusion));
- all are multiplied by the environment's intensity.

The cube lookups use *n* and the reflection direction turned into the environment's space: multiplied by the transpose of the environment entity's rotation, which for a rotation is its inverse.

### Ambient occlusion

The environment is assumed to reach every point from every direction above it, but under a character's feet, in a corner or inside a crease, nearby geometry hides part of it. **Ambient occlusion** (AO) is the fraction of the environment a point can see, weighted by the cosine to the normal as diffuse light weights it. Under a uniform environment it is exactly how much diffuse light falls, which is why environment light is scaled by it. It says nothing about punctual lights: that is what shadows are for.

Two sources are combined in `Model.slang`:

- **The material's occlusion texture**, baked with the mesh, for creases in the mesh itself, scaled towards 1 by the material's occlusion strength.
- **Screen-space ambient occlusion**, for everything around the point, computed each frame from the depth buffer by GTAO (see [Ambient occlusion](SceneRenderer.md#ambient-occlusion) in SceneRenderer.md for the passes, and `Gtao.slang` for the method), scaled towards 1 by `SceneView::ambientOcclusionStrength`. Opaque surfaces only: a blended or transmissive surface's pixel holds the occlusion of the opaque surface behind it.

They are combined by taking the smaller. Both estimate the same quantity, and a crease is often seen by both, so multiplying them would darken it twice.

**Why GTAO.** The alternatives considered for the screen-space term:

| Method | Verdict |
|---|---|
| Classic SSAO (random hemisphere samples tested against depth) | Simple, but its result has no physical meaning: its strength and look are tuned by eye, and it halos and over-darkens. |
| **GTAO** (ground-truth ambient occlusion, Jimenez et al. 2016: horizon-based, integrated analytically) | Computes the cosine-weighted visibility the environment integral needs, from the depth buffer alone. Cheap, well documented, and widely used. |
| Ray-traced AO | Best quality, and sees occluders off screen, but needs acceleration structures (rebuilt or refitted every frame for skinned meshes) and a denoiser. A large job for AO alone. |
| Analytic capsule AO for characters | Good contact darkening for skeletons, but only for characters. A possible supplement later, not a replacement. |

GTAO also leaves the door open: ray-traced AO can later write the same texture, and the shading stays as it is.

**How GTAO computes it.** With *V*(ω) 1 where direction ω escapes and 0 where it hits something, AO at a point with normal *n* is

  A = (1/π) ∫ V(ω) (n · ω) dω

over the hemisphere around *n*. GTAO evaluates the integral in **slices**: planes that contain the view direction *v* = normalize(−*p*) and one direction across the screen. Within a slice, the visible directions form one arc between two **horizons**, one each side, so two angles describe the slice's occlusion completely. For each pixel and each slice (`HorizonSearch` in `Gtao.slang`):

1. Project *n* into the slice plane. Its length |*n*ₚ| weights the slice, and its angle γ from *v* is the surface's tilt within the slice.
2. **Find the horizons.** Step along the slice's screen direction on both sides, out to the radius projected onto the screen. At each step, rebuild the sample's position *s* from depth, and keep the largest cos θ = normalize(*s* − *p*) · *v* on each side. Samples near the edge of the radius fade towards no occlusion, so distant geometry does not occlude and silhouettes do not halo.
3. Turn the cosines into angles h₁ ≤ 0 ≤ h₂ from *v*, and clamp them to the hemisphere around the projected normal: h₁ = γ + max(h₁ − γ, −π/2), h₂ = γ + min(h₂ − γ, π/2).
4. **Integrate analytically.** The cosine-weighted visible arc on one side has a closed form, â(h) = ¼ (−cos(2h − γ) + cos γ + 2h sin γ), and the slice's visibility is |*n*ₚ| (â(h₁) + â(h₂)).

The slices are averaged; an open, flat floor gives exactly 1. The closed form is what makes it "ground truth": given the horizons, nothing is approximated. The errors come from what a depth buffer cannot know (what lies behind the first surface, or off screen) and from finite sampling, which the noise pattern and the denoiser deal with (see [Ambient occlusion](SceneRenderer.md#ambient-occlusion) in SceneRenderer.md).

**Thin occluders.** A depth buffer cannot tell a thin pole from a wall, so a thin object occludes what lies behind it as if it were solid. GTAO implementations often add a heuristic that treats a sample well in front of its surroundings as thin; none is used yet.

**Multiple bounces.** AO treats the hidden part of the environment as black. In reality, the surfaces hiding it reflect light onto the point, so a bright surface in a crease is darkened much less than AO says, and a dark one about as much. `GetMultiBounceOcclusion` (`Pbr.slang`) applies the GTAO paper's fit to path-traced results: a cubic in AO whose coefficients depend on the albedo, taken as the surface's own base color, which never darkens more than AO itself. It gives the diffuse occlusion, a colour, since each channel's albedo differs:

  a = 2.0404 ρ − 0.3324, b = −4.7951 ρ + 0.6417, c = 2.7552 ρ + 0.6903
  A' = max(A, ((A a + b) A + c) A)

**Specular occlusion.** AO is measured over the hemisphere, but an environment reflection gathers light from a lobe around the mirror direction. A smooth surface facing the eye reflects a narrow cone of directions that mostly passes over the occluders around it; a rough one gathers from as wide a range as diffuse light. `GetSpecularOcclusion` uses Lagarde and de Rousiers' fit from AO, *N·V* and roughness: rough surfaces get about the AO, smooth ones facing the eye almost none of it, and grazing views more. A better estimate needs the direction of the visible cone (bent normals), which GTAO could output later.

Both now also apply to the material's occlusion texture, which used to scale all environment light, reflections included, by the same factor.

### Skybox

The environment cube is drawn behind the model (`Skybox.slang`). A single triangle covers the screen. Each pixel runs its screen position backwards through the projection and the camera's rotation (not its position, so the environment stays infinitely far away) to get a view direction, and reads the cube in that direction, exposed like everything else (and tone-mapped with it, at the end). It is drawn after opaque geometry at the far plane, with a depth test that passes only where nothing has been drawn, so it shades only the background pixels.

### Compute on the GPU

The precomputation is the renderer's first compute work. It needed:

- **compute pipelines** (`ComputePipelineSettings`), with `CommandList::Dispatch`;
- **storage textures** (`TextureUsage::Storage`, `DescriptorType::StorageTexture`), written by compute shaders one mip level at a time;
- **cube maps** (`TextureSettings::isCube`);
- **explicit barriers** (`CommandList::TransitionTexture`) between passes;
- **one-off command submission** (`GraphicsDevice::RunCommands`) outside the frame loop.

See [Renderer](Renderer.md) for these. Building a mip chain shows why barriers are needed: level *N* is written by one dispatch, then read by the next to make level *N + 1*. In between, a barrier makes the second dispatch wait for the first, makes its writes visible, and changes level *N* from the storage layout to the shader-resource layout. The other levels stay as they are, so the reading pass uses a view of level *N* alone.

The CPU could do the same work, more slowly, and that is what an asset compiler would do offline: environment maps are assets, and baking them once means loading never pays for it. GPU compute was chosen because it is the faster and more common way to do it at run time, which matters for environments that change, such as reflection probes recaptured as a scene changes.

## Atmosphere

A `SkyLight` with no panorama and the type **Atmosphere** shows the sky Earth's atmosphere makes from the scene's sun: blue overhead, pale and bright towards the horizon, with a white glow around the sun, red at sunset and dark at night, all from one physical model rather than colors chosen by hand. The technique is Sébastien Hillaire's, [*A Scalable and Production Ready Sky and Atmosphere Rendering Technique*](https://sebh.github.io/publications/egsr2020.pdf) (EGSR 2020), which Unreal's SkyAtmosphere uses; the atmosphere itself is the Earth model of Bruneton's [*Precomputed Atmospheric Scattering*](https://ebruneton.github.io/precomputed_atmospheric_scattering/) (2008, revised 2017).

| Piece | Where | What it does |
|---|---|---|
| `Atmosphere.slang` | `Renderer/Shaders/` | The model: the medium, phase functions, the tables' mappings, and the ray march. Maths only. |
| `AtmosphereLuts.slang` | `Renderer/Shaders/` | Compute shaders that make the three lookup tables. |
| `Atmosphere` | `Renderer/Atmosphere.h` | Owns the tables and records the passes that make them. |
| `Skybox.slang` (`AtmosphereFragmentMain`) | `Renderer/Shaders/` | Draws the sky from the tables, and the sun's disc. |

### Why it was chosen

The other common choices were analytic fits (Preetham 1999, Hosek and Wilkie 2012, and the Prague model of 2021, which fit formulas or tables to brute-force simulations) and Bruneton's precomputed scattering. The fits are cheap but are black boxes of coefficients, show no twilight (Preetham and Hosek-Wilkie) or need large data (Prague), and teach little about why the sky looks as it does. Bruneton's model is accurate everywhere, including from space, but precomputes 4D tables whose parameterisation is hard to follow, and changing the atmosphere means a slow rebuild. Hillaire's tables are small enough to remake in a fraction of a millisecond, each is one understandable step, it works in physical units that match the engine's lights, and its later parts (aerial perspective, the sun's colour on surfaces, lighting the scene) come from the same model and tables.

### The model

Light is scattered and absorbed by three things in the air, each thinning out with altitude (`SampleMedium`):

- **Air molecules** scatter in proportion to 1 / wavelength⁴ (Rayleigh scattering): blue about five times as much as red. Light scattered towards the eye from all over the sky is blue; sunlight that has crossed a lot of air has lost its blue and is red. Density falls exponentially with a scale height of 8 km.
- **Haze** (aerosols: dust, droplets, smoke) scatters all wavelengths alike and strongly forwards (Mie scattering, with Cornette and Shanks's phase function, anisotropy 0.8), and absorbs a little. It makes the white glow around the sun. Scale height 1.2 km.
- **Ozone** absorbs, mostly orange light, in a layer around 25 km. It keeps the sky overhead blue just after sunset, when its light has crossed the layer edgeways; without it twilight skies turn grey-yellow.

The planet is a sphere of radius 6,360 km with the atmosphere 100 km deep. Distances are in kilometres, so coefficients are per kilometre. The viewer stands 10 m above the ground at the top of the planet, with the world's y axis up; the ground curving away beneath long rays near the horizon is why the horizon is so much brighter than the zenith.

`SkyLight::AirDensity` and `Haze` scale the air and haze as multiples of Earth's clear-day values, and its ground color is the ground's albedo. Ozone and the planet are fixed: changing them is rarely wanted, and every exposed setting is a field on the component, in scene files and in C#.

**The sun** is the scene's brightest directional light, the one that casts cascaded shadows. Its intensity is taken as its illuminance *above* the atmosphere, as in Unreal. A scene with no directional light gets a default sun for the sky (100,000 lux, 30° above the horizon, ahead), which lights nothing else; the properties panel says so.

### Three lookup tables

Light reaching the eye from a direction is the sum, along the view ray, of sunlight scattered towards the eye at each point, dimmed on the way. Each point needs the sunlight reaching it, which has itself crossed the atmosphere; and light scattered more than once arrives from every direction. Marching all of that per pixel is far too slow, so it is split into tables (each RGBA16Float, made by `AtmosphereLuts.slang` and owned by `Atmosphere`):

1. **Transmittance** (256 × 64): the fraction of light surviving from a point to the top of the atmosphere, by the point's altitude and the direction's angle from its up. Made by summing extinction along the ray (40 steps) and taking its exponential. Bruneton's mapping spends texels near the ground and the horizon, where it changes fastest.
2. **Multiple scattering** (32 × 32), by altitude and the sun's angle from the zenith. See below.
3. **Sky view** (192 × 108): the sky the viewer sees, by direction, including the sun's illuminance. Each texel marches its ray (30 steps), adding single scattering (sunlight from the transmittance table, times the phase functions, shadowed by the planet) and multiple scattering (from its table), and, where the ray meets the ground, the sunlit ground's reflection. The atmosphere is the same all round the vertical, so a direction needs only its angle from the zenith and its azimuth relative to the sun's: the table's rows go from the zenith to the horizon to the nadir, squeezed towards the horizon, and its columns from towards the sun to away from it.

The first two depend only on the atmosphere's settings and are made again only when those change. The sky view depends on the sun too, and is made again in `SceneRenderer::BeginFrame` whenever the sun has moved or changed, for a small fraction of a millisecond; a still sun costs nothing. The tables are shared by the frames in flight, like the shadow maps, with barriers ordering each frame's writes after the last frame's reads.

**Steps.** Along each ray, steps grow with the square of their index: short near the viewer, where a ray from the ground meets the densest air, and long far away, where most rays are high in thin air. Each step's contribution is integrated analytically across it, *S (1 − e^(−σt·d)) / σt* for in-scattered light *S*, extinction *σt* and step length *d*, rather than *S·d*: a long step through dense air can then never add more light than it lets through.

### Multiple scattering

Light scattered twice and more brightens the whole sky, and is most of what lights it at twilight, but tracing each order is too slow. Hillaire makes two simplifications:

- Light scattered more than once has been spread around so much that it arrives nearly equally from all directions, so it is scattered with a uniform phase function.
- A point's surroundings, the few kilometres light travels between scatterings, are like the point itself, so each order of scattering returns the same fraction *f_ms* of the previous order's light to it.

Then if *L₂* is the light arriving after scattering twice, all orders together are the geometric series *L₂ (1 + f_ms + f_ms² + …) = L₂ / (1 − f_ms)*. Each texel finds *L₂* and *f_ms* by marching 64 rays spread evenly over the sphere (20 steps each): *L₂* is the average sunlight scattered once towards the point with the uniform phase, and *f_ms* the average fraction of uniform light scattered back. The sky-view march multiplies the table's value by each point's scattering coefficient.

### Drawing the sky

The skybox's `AtmosphereFragmentMain` turns each pixel into a world direction, works out the two angles, and reads the sky-view table. The sun's disc is added on top: a disc of the real sun's angular size (0.533°) whose luminance delivers the sun's illuminance (illuminance over the solid angle it covers, about 1.5 billion cd/m² for a 100,000 lux sun), dimmed and reddened by the transmittance along the view ray, with its edge antialiased over a pixel. The output is clamped to 32,768, half the largest half float: the disc overflows the HDR target at all but very bright exposures, and an infinity would spread through bloom's sums. The tables are in cd/m², so only the exposure scales them; `SkyLight::Intensity` does not apply, and neither does the entity's rotation, since the sky turns with its sun.

### Lighting surfaces

The atmosphere lights surfaces as any environment does, through image-based lighting (see [Precomputation](#precomputation)), from environment maps made from its sky-view table: an `EnvironmentMaps` made for the `Atmosphere`. Its first pass (`AtmosphereToCube` in `Ibl.slang`) fills the environment cube's level 0 by reading the table in each texel's direction, exactly as the skybox does (`SkyViewLutUvForDirection`), and the usual passes make the mip chain, the specular cube and the irradiance cube from it.

Three things differ from a panorama's maps:

- **No sun's disc.** The scene's directional light is the sun's direct light already; a disc in the cube would light every surface with it a second time, through the specular and irradiance cubes. The cube holds the sky and the ground only.
- **Smaller.** Without the disc the sky has no sharp detail, so the environment cube is 128² and the specular cube 64² (still six levels, down to 2²), a sixteenth of a panorama's texels. The 32² level that irradiance and rough reflections are summed over is unchanged, so the summing passes cost the same per output texel, over far fewer texels. Remaking the maps takes a fraction of a millisecond on a fast GPU, against a quarter of a second for a panorama.
- **Remade, not made once.** A panorama's passes are made, run with `RunCommands`, which waits for the GPU, and thrown away. The atmosphere's are kept, with their descriptor sets, and `EnvironmentMaps::Update` records them into the frame's command list whenever `Atmosphere::Update` reports that the sky changed. The maps are shared by the frames in flight, with the same barriers as the tables. The BRDF lookup table never changes, and is made once.

The maps are in cd/m² and world space, so the renderer reads them with an intensity of 1 and no rotation. Their brightness follows the sun: at sunset the sky's light dims and warms with it, and at night it is gone, leaving only the scene's own lights.

Remaking the maps whenever the sun moves at all, rather than past some threshold, keeps their lighting exactly in step with the sky. A sun dragged in the editor remakes them every frame, which is affordable at their size; a game that moves its sun every frame would want them spread over several frames, a level or a face at a time.

### The sun's light on surfaces

The atmosphere's sun is a directional light whose intensity is its illuminance *above* the atmosphere. The light that reaches the scene has crossed the air on the way, so the renderer multiplies it by the transmittance from the viewer towards the sun, the same that dims and reddens its disc in the sky. Overhead that keeps about 94% of red and 76% of blue; two degrees above the horizon, through some twenty times as much air, a third of red and under 1% of blue, so a low sun lights the scene dim and orange. The renderer applies it only in atmosphere mode, and only to the light chosen as the sun (`FindSun`, the brightest directional light); other lights, and every other kind of sky, are unchanged.

The transmittance is computed on the CPU (`ComputeSunTransmittance` in `Atmosphere.h`), not read from the transmittance table on the GPU. It is one ray, a 40-step march of optical depth exactly like the table's, done once per frame; reading the table back would cost a GPU round trip and arrive a frame or more late, and sampling it in the lighting shader would hide the light's real colour from the CPU, which picks the shadow-casting light by brightness and may need the colour for other things later. The price is that the atmosphere's constants exist twice, in `Atmosphere.slang` and `Atmosphere.cpp`; each points at the other, and a test checks that the CPU's result matches the table read back from the GPU.

The planet's shadow is part of it. The sun's disc is 0.53° across, so the light does not stop the moment its centre reaches the horizon (which, from 10 m up, is about 0.1° below horizontal): the transmittance is scaled by the fraction of the disc still above the horizon, taken as linear in its centre's elevation, and is zero once the disc has set. Without that the scene's light would switch off in one frame as the sun crossed the horizon.

Picking the shadow light comes after the dimming, so at sunset a second, weaker directional light can take the cascaded shadows from a sun that is now dimmer than it; a scene with one sun is not affected, and a sun below the horizon, lighting nothing, casts no shadows.

### Not yet done

These are the next steps, in order:

- **Aerial perspective:** distant geometry hazed and tinted by the air between it and the eye, from a small 3D table of in-scattering and transmittance over the view frustum. It needs the sky-view table per view, at the camera's real altitude, which is when the camera's height starts to count.
- **Clouds,** volumetric, as a layer of their own.
- **Flying above the atmosphere.** The viewer is always at the ground; seeing the planet from space needs the sky marched per pixel outside the atmosphere, as Hillaire does.
- **Limb darkening:** a real sun is darker towards its edge.

## Emission

OpenPBR's emission is a luminance, `emission_luminance`, in nits (candela per square metre), tinted by `emission_color`. That is the unit of the light surfaces reflect, so emission is added to the reflected light *before* exposure and exposed with it, as a camera sees it: an emitter is brighter on screen in a dark scene, where the camera opens up, than in daylight, and a lamp that glows at night can all but vanish in sunshine. For reference, a phone screen is about 500 nits and a fluorescent tube about 10,000. The material's constants carry the product of luminance and color, which the emission color texture tints.

glTF's emission has no unit: viewers show an emissive value of 1 (`emissiveFactor` times `KHR_materials_emissive_strength`) as display white, whatever the lighting. The importer converts it with `GltfEmissionLuminance` (`Asset/ModelData.h`), 1.2 × 2¹⁵ ≈ 39,000 nits, which is display white at the engine's default exposure, EV100 15 (see [Exposure](#exposure)). Models then look as they do in other viewers under the default daylight exposure, and glow brighter than that under a darker one. The alternatives were worse: a physically typical value (a few hundred nits) would make every imported emitter invisible at the default exposure, and keeping emission unexposed, as the engine did before, would make OpenPBR's unit meaningless. The cost is that emitters authored as dim glows come out bright in dark scenes; their luminance can be lowered in the material.

## Grid pattern

A material can draw a procedural grid over its base color (`MaterialGrid` in `Asset/AssetTypes.h`), the kind of "prototype grid" material used to block out levels before real art exists: lines around cells of a set size in metres, optionally finer lines within each cell, a faint checkerboard, and separate tints for floors and walls, so that scale and slope can be judged at a glance. It is not part of OpenPBR, which describes how a surface reflects light, not where its color comes from; it only changes `base_color`, before shading, so the rest of the material (roughness, coat and so on) still applies. The maths is in `Renderer/Shaders/GridPattern.slang`, which the editor's ground grid (`PikzelEd/ViewportGrid.slang`) shares.

**No textures.** Everything is computed from the pixel's position, so the lines are sharp at any distance up close and need no texture coordinates: a grid material can go on any mesh, at any scale, and lines continue from one object to the next. In *World* space the grid is fixed in the world. In *Object* space it moves and turns with the object, using the mesh-space position scaled by the model matrix's scale, so cells stay the same size in metres however the object is scaled; the vertex shader passes that position along for every material, which costs one interpolant.

**Projection along three axes.** The pattern is 2D, so it is drawn three times, onto the planes facing along x, y and z, and the three are blended by how directly the surface faces each axis ("triplanar" mapping). The weights are the normal's components raised to *blend sharpness* and normalised, so that a floor gets only the y projection and a 45-degree slope an even mix; higher sharpness confines the mixing to surfaces close to 45 degrees. This also keeps a surface that lies exactly along a grid line, such as a floor at y = 0, from being drawn as solid line: that line belongs to the x and z projections, which have no weight on a floor. The floor and wall tints follow the same weights. The interpolated vertex normal chooses the weights, not the normal-mapped one, so bumps do not break up the lines; on a box whose normals are averaged at the corners the projections smear across each face, so blocking-out meshes should have hard edges (the engine's primitives do).

**Antialiasing.** A computed pattern has no mip maps, so it filters itself, from the screen-space derivatives of its coordinates:

- *Lines* use Ben Golus's [pristine grid](https://bgolus.medium.com/the-best-darn-grid-shader-yet-727f9278b9d8): a line thinner than a pixel is drawn one pixel wide and faded to keep the coverage its true width would give, and where the cells shrink below two pixels the lines fade to that average coverage as a flat tone instead of shimmering into moire. Each axis is measured separately, so lines seen at grazing angles stay even.
- *The checkerboard* is averaged exactly over a box the size of the pixel's footprint (Inigo Quilez, "Filtering procedural textures"): the integral of a square wave is a triangle wave, so the average across the footprint is a difference of two triangle-wave values. Far away it tends to a flat 50% tone.

The derivatives need every pixel of a 2x2 quad to run the same code, which holds because the material's features are the same for a whole draw.

**Why a built-in pattern rather than material graphs.** The general answer to "procedural materials" is a node graph compiled to shader code, with a shader and pipeline per material. That is a much larger system (code generation, a pipeline cache, per-material parameter layouts from reflection, an editor), and it should wait until there are several patterns to justify it. A fixed pattern is one feature bit in the existing shader, like the OpenPBR layers, at no cost to materials that do not use it. Its functions are written to become graph nodes later.

## Tone mapping

Exposed values can still exceed 1: highlights, bright lights, emission. Clipping them turns highlights into flat patches and shifts hues as one channel saturates before the others. A **tone mapper** compresses the range smoothly.

The engine uses Khronos's [PBR Neutral](https://github.com/KhronosGroup/ToneMapping) tone mapper, designed for showing glTF materials faithfully. Below about 0.8, colors pass through almost unchanged, so a material's base color looks like its base color. Only highlights are compressed, desaturating towards white as they approach it. Filmic curves such as ACES add contrast and shift hues across the whole range, which suits a graded game look but misrepresents materials. A game would choose its own curve. For a model viewer, neutral is right.

**Tone mapping is a pass of its own** (`ToneMap.slang`), at the end of each view. Surfaces and the skybox write exposed values, not yet tone-mapped, into a 16-bit float HDR target; the pass then reads each pixel, mixes in the bloom (see [Bloom](SceneRenderer.md#bloom)), applies the curve, and writes the result to the caller's sRGB target. See [HDR target](SceneRenderer.md#hdr-target).

Until the HDR target existed, each fragment was tone-mapped before it was written to the sRGB back buffer. For opaque surfaces that gives the same result. For blended surfaces it is subtly wrong, because blending then happens on tone-mapped values rather than on light: a glass pane over a bright highlight compressed the highlight first and blended the compressed value. Blending now adds and mixes light, as it should, and only the final mix is compressed.

**Exposure is still applied in the surface shaders**, not in the tone mapping pass. Scene luminances range over many orders of magnitude (the sun is around 10⁹ nits, a dim room a few), beyond half precision's maximum of about 65,000. Multiplying by the exposure first ("pre-exposure") brings everything the camera is set for to around 1, where half floats have their best precision, and leaves enough headroom for highlights. Automatic exposure measures this pre-exposed image and feeds later frames' exposure (see [Automatic exposure](#automatic-exposure)).

## Checking it

These checks were used during development, on both Vulkan and D3D12:

- **A grid of spheres** (generated, not in the repository), with metalness increasing upwards and roughness increasing to the right, on a ground plane. It shows that highlights spread and dim as roughness rises, that metals take on their base color in reflections and lose diffuse reflection, and that dielectrics keep a white highlight.
- **The same grid with a point light and a spot light**, and no sun. It shows inverse-square falloff, the spot cone's inner and outer edges, light colors, the exposure chosen from the lights, and an emissive sphere (since emission is exposed, it now glows brighter than display white at the dim exposure).
- **Sponza**, for a textured scene with metallic-roughness textures and normal maps. Both copies in circulation (the older one and the current Khronos one) must render identically; see [Normal mapping](#normal-mapping).
- **DamagedHelmet**, which has a normal map but no tangents in the file, so its tangents come from MikkTSpace.
- **A test scene with a spot light and two point lights**, generated by a script: a floor, columns and boxes on every side of one point light, and a shelf above it. Each point light's shadows should point straight away from it on every side, which shows that every cube face is the right way round; the shelf should shadow the spot light but not the point light beneath it. Identical on Vulkan and D3D12, with no validation messages.
- **Sponza under the default sun**, for shadows: arches, columns and hanging cloth cast sharp, attached shadows onto the floors and walls, with no acne on lit surfaces, identical on Vulkan and D3D12, and with no hazards reported by Vulkan's synchronisation validation. With `--show-cascades`, the four tints should run red to yellow from near to far, and the bands should stay put as the camera orbits, with a short gradient where each blends into the next.
- **A street of about 40 lamps**, for clustered lighting: no pool of light has a straight or blocky edge, the image is the same as with every light at every pixel, and the light cluster view is hottest where the lamps' ranges overlap. Walking along it, the lamps' shadows fade in and out, and none appears or vanishes in one frame.
- **FlightHelmet**, with several normal-mapped materials on one model.
- **DamagedHelmet and the USD shader ball under a studio HDRI, and Sponza under an outdoor sky** ([Poly Haven](https://polyhaven.com), CC0), for image-based lighting: metals reflect their surroundings, roughness blurs reflections, and the skybox lines up with the reflections in the model. The environment and skybox come out identical on Vulkan and D3D12.
- **The sphere grid under the default sky**, where the sky's gradient shows in the smooth metals.
- **The atmosphere**, by a GPU test (`tests/Renderer/AtmosphereTests.cpp`) that makes the sky-view table and reads it back: with the sun 60° up, the zenith is blue at about 1,500 cd/m², the horizon brighter and paler, and the ground below about albedo / π of the sun's illuminance on it; with the sun 2° up, the horizon towards it is red and far brighter than away from it; with the sun 30° below the horizon, the sky is black. A third test makes the atmosphere's environment maps and reads back the irradiance on a wall: a few thousand lux with the sun 30° up, more facing the sun's side of the sky than away from it, and none at night. The skybox's drawing of the sky, and the lighting it gives surfaces, have also been checked by eye in the editor.
- **Bloom**, with some of the grid's spheres and its emissive sphere moved among them, under an outdoor sky: at the viewer's chosen exposure the emitter's glow spreads over its neighbours, at EV100 8 it has a soft halo whose brightness falls off smoothly with distance, and at EV100 13 only a faint one. Identical on Vulkan and D3D12, with no validation messages, including after the window is resized.

The OpenPBR change (tier 1 of [OpenPbrPlan](OpenPbrPlan.md)) was checked by unit tests of the material file and import mapping, and by evaluating the new formulas numerically: EON's analytic albedo matches its BRDF integrated over the hemisphere to within 0.05%, F82-tint with a white tint equals Schlick's Fresnel exactly, and the dielectric with the default index of refraction equals the previous `KHR_materials_specular` Fresnel exactly for any specular weight. It has not yet been compared by eye with reference scenes.

The optional layers (tier 2 of the plan) are checked by a **white furnace test** (`tests/Renderer/PbrFurnaceTests.cpp`, with the shader `tests/Renderer/Shaders/PbrFurnace.slang`), which runs `Pbr.slang`'s own functions on the GPU. A surface in a uniformly white environment reflects exactly its directional albedo, so a material that absorbs nothing must reflect 1, and no material may reflect more. For each of twelve materials, seen from three angles, a compute shader integrates `EvaluateReflectance` over the hemisphere by Monte Carlo (a million samples, with multiple importance sampling of the diffuse and both GGX lobes), and runs `ShadeEnvironment` in a white environment made by `EnvironmentMaps`. The test checks that the integral is at most 1, that it is 1 for the white materials, and that environment lighting agrees with it. For a transmissive material, both add `EvaluateTransmissionWeight`, the light it lets through from behind, which in the furnace is white too: what it reflects and what it transmits must make 1. Clear glass, water, a rough diamond, a half-transmissive dielectric, and glass under a coat, and under fuzz and half a coat, come within about 0.1% of 1. The same harness checks the Beer–Lambert function: 1 at distance 0, the color at the depth, its square at twice the depth, and the plain tint at depth 0. White dielectrics, metals, coats over each, fuzz over each, and thin films over each come out within 1.2% of 1 (most within 0.5%; the largest gap is the fully rough metal, where the 128 by 128 table and the compensation are least exact), and environment lighting agrees with the integral as closely. The exception is anisotropy (see [Anisotropy](#anisotropy)), allowed up to 1.03. The test is skipped on a machine without a GPU.

For the optional layers, the Khronos sample assets show each one against a reference: [`ClearCoatTest`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/ClearCoatTest) (rows of coat weight and roughness, with a coat normal map that should bump the coat but not the base), [`SheenChair`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/SheenChair) (velvet that should brighten towards its silhouette), [`IridescenceLamp`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/IridescenceLamp) (colors that shift with angle and with the thickness texture) and [`CompareAnisotropy`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/CompareAnisotropy) (highlights that stretch along the direction the texture gives, and turn with the rotation). These have not yet been checked by eye.

Transmission (tier 3) was compared by eye with four Khronos sample assets, on Vulkan and D3D12, which give the same image with no validation messages:

- [`TransmissionTest`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/TransmissionTest): spheres that are transmissive, cut out and transmissive, textured and metallic. The tinted spheres show the checkered backdrop through them, the rough row blurs it, the metallic row is opaque, and the transmission texture's stripes alternate between see-through and not, as in the reference. Its labels are emissive with glTF's value of 1, which at the viewer's exposure for that sky (EV100 0.9) is far above white, so they bloom over the whole scene; with their emission removed, the spheres match.
- [`TransmissionRoughnessTest`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/TransmissionRoughnessTest): tiles whose roughness rises to the right and index of refraction upwards. The backdrop is seen through the tiles, tinted, sharp through the smooth ones and blurring to the right, as in the reference. This scene found a bug: glTF leaves `metallicFactor` at its default of 1 when a texture holds the metalness, and the renderer took that for a metal and turned transmission off.
- [`AttenuationTest`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/AttenuationTest): cubes of increasing size and thickness grow more deeply blue, by the thickness factor, its texture and the node's scale alike, and the attenuation distance row changes as in the reference.
- [`IORTestGrid`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/IORTestGrid): solid spheres by index of refraction. The black, opaque spheres reflect more as the index rises, and the transmissive ones vanish at an index of 1. The others show the single-interface approximation above: where the reference shows the backdrop inverted, the engine shows a shrunken view of the backdrop just behind each sphere's middle. With the thickness reduced to 1 cm they show the backdrop almost unbent, as expected.

`TransmissionThinwallTest`, `DragonAttenuation` and `MosquitoInAmber` have not been checked yet.

The Khronos sample assets [`MetalRoughSpheres`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/MetalRoughSpheres), [`LightsPunctualLamp`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/LightsPunctualLamp) and [`NormalTangentMirrorTest`](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/NormalTangentMirrorTest) are good further checks. The last is designed to catch exactly the tangent handedness mistakes described above.

## Not yet done

In roughly the order they are likely to come:

- **More shadows.** The cascades could be re-rendered less often when they barely change, and fit their range to the visible depths (see [Cascades](#cascades)). Spot and point light shadows are rendered once, for static scenes; moving lights or objects need them updated, a few lights per frame. Still to come: soft shadows whose softness depends on the distance to the caster, a way to mark meshes that should not cast shadows, and shadows from the sun in an HDR panorama.
- **More of transmission:** dispersion; transmission of punctual lights through rough glass; copying the depth with the colour to reject samples in front of the surface and to blur by the distance to the background; coloured shadows from transmissive surfaces; subsurface scattering (see [OpenPbrPlan](OpenPbrPlan.md#tier-3-transmission-subsurface-and-volume)).
- **More of automatic exposure:** centre-weighted or spot metering, and a per-level or per-volume override of the camera's range.
- **Reflection probes and local reflections.** One environment, infinitely far away, cannot show the room a surface is in. Local probes (environments captured at points in the scene, with parallax correction) and screen-space or ray-traced reflections handle nearby surroundings.
- **Baking environments offline** in the asset compiler, rather than at load time.
- **Better ambient occlusion:** bent normals from GTAO for specular occlusion and for the irradiance lookup, a thin-occluder heuristic, and ray-traced AO when ray tracing arrives (see [Ambient occlusion](#ambient-occlusion)).
- **Specular anti-aliasing.** Small, shiny details shimmer under motion. Filtering roughness by how fast the normal changes across a pixel (Tokuyoshi and Kaplanyan 2019) reduces this.
