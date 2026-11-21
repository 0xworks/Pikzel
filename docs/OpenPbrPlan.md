# OpenPBR Plan

A plan for moving the engine's material model from glTF metallic-roughness (plus a few extensions) to the [OpenPBR Surface](https://academysoftwarefoundation.github.io/OpenPBR/) model, v1.1.2 at the time of writing. It is a plan, not a description of the code: sections move into [Lighting.md](Lighting.md), [AssetSystem.md](AssetSystem.md) and [SceneRenderer.md](SceneRenderer.md) as each step lands, and this file goes once the plan is done or abandoned.

## Why OpenPBR

- **One documented model instead of a growing list of extensions.** Today a material is glTF's core model plus `KHR_materials_specular` and `KHR_materials_emissive_strength`, and each further extension (clearcoat, sheen, anisotropy, iridescence, transmission) would add its own parameters and its own way of combining with the rest. OpenPBR defines all of these as layers of one model, with one rule for how they combine, and its specification explains each term. That makes the shader easier to study: every parameter and formula has a public reference.
- **It is where the industry has converged.** It succeeds Autodesk Standard Surface and Adobe Standard Material, which most DCC tools already export to, and is maintained by the Academy Software Foundation alongside MaterialX.
- **glTF still maps onto it.** glTF remains the interchange format (AGENTS.md). Its material extensions correspond to OpenPBR layers closely enough that imported assets keep their look (see [Mapping glTF](#mapping-gltf)).
- **Now is cheap.** Editable `.pkmat` materials and per-instance overrides have only just landed, so few material files exist and the material editor is still small.

The specification explicitly allows approximations "trading off accuracy for efficiency", down to a single Lambert BRDF in the extreme. That is the licence for a real-time implementation: we keep OpenPBR's parameters and meaning exactly, and approximate its lobes with the standard real-time techniques, documenting each approximation.

## What OpenPBR is

A surface is a stack of layers, from the bottom up:

- **Base.** A mix, by `base_metalness`, of a conductor (metal) and a dielectric. The dielectric is a glossy-diffuse slab, which subsurface scattering or transmission can partly replace.
- **Specular.** The base's microfacet interface: `specular_weight`, `specular_color`, `specular_roughness`, `specular_roughness_anisotropy` and `specular_ior`. There is no separate metal parameter group. Metals use `base_color` for their head-on color and `specular_color` for an edge tint.
- **Thin film**, an optional iridescent film on the base's interface.
- **Coat**, an optional clear or tinted layer on top, with its own roughness and IOR, which darkens and blurs what is under it.
- **Fuzz**, an optional dusty or velvet layer on top of everything.
- **Emission**, plus geometry settings: `geometry_opacity`, `geometry_thin_walled`, and separate normals and tangents for the base and coat.

Layers combine by **albedo scaling** (the Standard Surface approach): a layer on top of a substrate gives `f_top + (1 − E_top) · f_sub`, where `E_top` is the top layer's directional albedo, the fraction of light it reflects in that direction. Light the top layer reflects never reaches the layer under it, so energy is conserved without simulating bounces between layers. Real-time renderers need tables of `E` for each lobe, which ties this plan to the multiple-scattering compensation that comes first (see [Step 0](#step-0-multiple-scattering-compensation)).

## Mapping glTF

| glTF | OpenPBR | Notes |
|---|---|---|
| `baseColorFactor` RGB, texture | `base_color` | |
| `baseColorFactor` alpha | `geometry_opacity` | Alpha mode and cutoff stay engine settings. |
| `metallicFactor` | `base_metalness` | |
| `roughnessFactor` | `specular_roughness` | Both are perceptual roughness, α = r². |
| `KHR_materials_specular` factor | `specular_weight` | |
| `KHR_materials_specular` color | `specular_color` | Approximate: glTF's color tints a dielectric's head-on reflectance only, OpenPBR's its reflection at every angle, and also a metal's edges. |
| `KHR_materials_ior` | `specular_ior` | glTF's default is 1.5, the same as OpenPBR's. |
| `emissiveFactor`, `KHR_materials_emissive_strength` | `emission_color`, `emission_luminance` | Converted to nits (see [Decisions](#decisions)). |
| `KHR_materials_clearcoat` | `coat_*` | glTF's coat IOR is 1.5, OpenPBR's default 1.6; glTF has no coat darkening. |
| `KHR_materials_sheen` | `fuzz_*` | Approximate: glTF uses the "Charlie" sheen BRDF, OpenPBR a microflake model. |
| `KHR_materials_anisotropy` | `specular_roughness_anisotropy`, `geometry_tangent` | glTF's strength and rotation become an anisotropy amount and a rotated tangent. |
| `KHR_materials_iridescence` | `thin_film_*` | glTF's thickness is in nanometres, OpenPBR's in micrometres. |
| `KHR_materials_transmission`, `KHR_materials_volume` | `transmission_weight`, `transmission_color`, `transmission_depth`, `geometry_thin_walled` | Tier 3; see [its mapping](#mapping-gltf-1). Thickness becomes an engine setting. |

The importer converts at import time, so `MaterialAsset` holds OpenPBR parameters only and the shader never sees glTF's names. FBX materials go through the same conversion via the glTF-shaped data the FBX importer already produces.

## Tiers

Each step builds, passes its tests and is committed on its own. Each one changes how materials look in a way that can be checked against reference scenes (see [Testing](#testing)).

### Step 0: multiple-scattering compensation

Done. Single-scattering GGX loses the light that bounces between microfacets more than once, so rough surfaces, rough metals most of all, came out too dark. The specular lobe is now scaled by Turquin's (2019) factor, `1 + F0 · (1 / E_ss − 1)`, with `E_ss = A + B` from the existing split-sum lookup table, for environment lighting and punctual lights alike. Turquin is among the multiple-scattering treatments the OpenPBR specification lists. See [Multiple scattering](Lighting.md#multiple-scattering) for the derivation and the alternatives.

### Tier 1: the OpenPBR base and specular layers

Done (2026-11-20). Every material is an OpenPBR material, and glTF assets look as they did, apart from the deliberate changes below. [Lighting.md](Lighting.md#the-brdf) describes the BRDF, and [AssetImport.md](AssetImport.md#materials) the glTF mapping. Two things turned out differently from the plan: version 1 files are refused rather than converted (item 1), and the diffuse lobe is now layered under the dielectric's specular by albedo scaling, which darkens dielectric diffuse slightly (about 4% head-on, more towards grazing angles) compared with glTF's per-light Fresnel weighting, under environment light as well as punctual lights. That is OpenPBR's layering rule, and tier 2's layers build on it.

1. **Material data and files.**
   - `MaterialAsset` gets OpenPBR's base, specular, emission and geometry parameters, with the specification's defaults and ranges. Unused layers (coat, fuzz, thin film, transmission, subsurface) are added in the tier that implements them, not as dead fields now.
   - `.pkmat` version 2, with the specification's parameter names (see [Decisions](#decisions)). Version 1 files are refused with an error saying why, and made again in the editor: few existed, and a conversion path was not worth keeping (decided 2026-11-20).
   - The importers convert glTF materials as in the table above, adding `KHR_materials_ior`.
   - The material editor shows the new parameters, grouped by layer as the specification groups them.
2. **Specular by IOR.** A dielectric's head-on reflectance comes from `specular_ior` (`((ior − 1) / (ior + 1))²`), scaled by `specular_weight` and tinted by `specular_color`, replacing the fixed 0.04.
3. **Metal edge tint.** Conductors use the F82-tint Fresnel (Hoffman 2019, Kutz 2021), so `specular_color` tints a metal's reflection near grazing angles, as real metals such as gold and copper show. With a white `specular_color` it matches Schlick, so current metals are unchanged.
4. **Rough diffuse.** `base_diffuse_roughness` selects energy-preserving Oren–Nayar (EON; Portsmouth, Kutz and Hill 2024) instead of Lambert. At 0 it is Lambert, so current materials are unchanged; above 0 it gives the flatter, back-scattering look of clay, plaster and the moon. EON has an analytic directional albedo, which is what the layering needs, and an analytic approximation of its irradiance for image-based lighting.
5. **Emission and opacity** under their OpenPBR names. Opacity stays the existing alpha blending and cut-outs; thin-walled is stored, and only matters once transmission exists.

### Tier 2: the optional layers

Done (2026-11-20). [Lighting.md](Lighting.md#how-the-lobes-combine) describes the layers and how they combine, and [AssetImport.md](AssetImport.md#materials) the glTF and FBX mappings. `.pkmat` version 2 gained the layers' parameters as optional fields, off at their defaults, rather than becoming version 3: every version 2 file is still valid, and means what it meant. Where the work differed from the plan:

- **Fuzz needs no table.** Zeltner et al.'s albedo and LTC coefficients are used through the authors' rational fits (as in MaterialX), which are closed-form, so no fuzz table is generated in `Ibl.slang`.
- **Coat anisotropy and its tangent are not implemented.** glTF has no source for them, and they would double the anisotropic code for a rare look.
- **A coated metal's Fresnel is unchanged.** F82-tint is defined against air; under a coat the metal is left as it is, slightly too bright.
- **Approximations measured by the white furnace test.** A thin film's albedo uses the Schlick curve through the film's reflectance towards the eye (the plain reflectance lost 9% at grazing angles). An anisotropic lobe's albedo is the isotropic table's at the average roughness, which gains up to 2.6% at grazing views along the tangent.
- **Imports are approximate where the models differ:** glTF sheen becomes fuzz, and glTF anisotropy changes `specular_roughness` to match both of glTF's alphas. FBX's coat, sheen and thin film are imported from ufbx's physically based maps; there is no FBX test file with them, so that path has no unit test.
- **The material descriptor set has 15 textures**, and the device's descriptor pool was raised from 4,096 to 16,384 textures to keep room for as many materials as before.
- **Not yet compared by eye** with `ClearCoatTest`, `SheenChair`, `IridescenceLamp` and `CompareAnisotropy` (see [Checking it](Lighting.md#checking-it) for what to look for).

1. **Coat.**
   - A second GGX lobe on top, with its own roughness, IOR, color and normal (`geometry_coat_normal`).
   - Combined by albedo scaling, using the split-sum table with the coat's head-on reflectance for `E_coat`.
   - The coat tints what is under it, as light passes through it twice, and roughens the base's specular (the specification widens the base lobe by the coat's roughness).
   - `coat_darkening`: light reflected back down inside the coat darkens and saturates the base, as varnish does to wood.
   - Imports `KHR_materials_clearcoat`.
2. **Fuzz.**
   - A sheen lobe on top of everything, for cloth, dust and peach skin.
   - The specification derives it from microflake theory; the real-time form is Zeltner et al. (2022), a fitted LTC lobe with a small table for its albedo, which the layering needs.
   - Imports `KHR_materials_sheen`, approximately.
3. **Specular anisotropy.**
   - Anisotropic GGX with the specification's roughness split (α_t and α_b from `specular_roughness` and `specular_roughness_anisotropy`), along the tangent.
   - Direct lights are exact. Image-based light uses the usual bent-reflection-vector approximation, since the prefiltered environment is isotropic.
   - Imports `KHR_materials_anisotropy`.
4. **Thin film.**
   - Belcour and Barla (2017), replacing the base interface's Fresnel with the film's interference, for soap bubbles, oil slicks and heat-tinted metal.
   - Imports `KHR_materials_iridescence`.

### Tier 3: transmission, subsurface and volume

Transmission first, planned in detail below; subsurface and volume scattering after it, planned when transmission is done. Each needs renderer features as well as shading:

**Transmission, steps 1 to 5: done (2026-11-21).** Dispersion (step 6), subsurface and volume scattering are not done. [Lighting.md](Lighting.md#transmission) describes transmission and its approximations, [AssetImport.md](AssetImport.md#materials) the glTF and FBX mappings, and [SceneRenderer.md](SceneRenderer.md#scene-colour) how transmissive surfaces are drawn. Where the work differed from the plan:

- **Transmissive surfaces write depth** unless they are blended (step 2). Without it, a double-sided glass object drew its far side over its near side. Blended surfaces behind a glass are hidden by it, which the copy already implied.
- **Transmissive surfaces cast no shadows.** They are kept out of the shadow passes; coloured shadows need shadow maps that store transmittance.
- **The coat's darkening sends light into transmission** (step 3). The light a coat reflects back down onto a transmissive body is transmitted, not absorbed, so the transmitted part is *1 − E_dielectric(v) × darkening* rather than *1 − E_dielectric(v)*. Found by the white furnace test, which lost 7% at grazing angles for glass under a coat otherwise.
- **A metalness texture keeps transmission on.** A material counts as a metal, and skips transmission, only with a metalness of 1 and no metalness texture: glTF leaves the factor at 1 when a texture holds the metalness (`TransmissionRoughnessTest` does).
- **Thin-walled surfaces, and solids with no thickness yet, use the color as a plain tint**, whatever their depth, since light travels no distance inside them.
- **The base color texture is not folded into `transmission_color`,** only the factor: OpenPBR's transmission color has no texture.
- **FBX has no thickness,** so FBX transmissive solids neither refract nor absorb until one is set.
- **The material descriptor set has 17 textures** (transmission weight and thickness), so the device's pool still holds over 900 materials.
- **Reference scenes** `TransmissionTest`, `TransmissionRoughnessTest`, `AttenuationTest` and `IORTestGrid` were checked by eye (see [Checking it](Lighting.md#checking-it)); `TransmissionThinwallTest`, `DragonAttenuation` and `MosquitoInAmber` were not. The roughness blur heuristic looked good enough on `TransmissionRoughnessTest`, which was compared with the Khronos screenshot, not the Khronos viewer itself.
- **The material editor's Transmission group** was built and the editor runs, but the group has not been tried by hand.

- **Prerequisites,** both built: an HDR render target with a separate tone mapping pass (see [HDR target](SceneRenderer.md#hdr-target)), and a copy of the opaque scene, with a chain of blurrier mip levels, that blended surfaces can read (see [Scene colour](SceneRenderer.md#scene-colour)).
- **Transmission:** refraction through clear and rough glass and water, with absorption, and thin-walled surfaces for leaves, paper and bubbles. The steps below.
- **Subsurface:** a screen-space diffusion pass (separable, as in Jimenez et al. 2015) for skin, wax and marble, with `subsurface_color` as plain diffuse until it exists, as the specification allows. Not planned in detail yet.
- **Volume scattering** inside transmissive objects (`transmission_scatter`) is the least likely to be worth it in real time. Not planned.

#### What transmission is in OpenPBR

Transmission is a third choice for the dielectric's body, beside the glossy-diffuse slab and subsurface. The dielectric's interface (its specular lobe, `specular_*`) is unchanged; what passes through it is no longer scattered diffusely but carries on, refracted, through the object:

```
f_dielectric = specular_color × f_dielectric_specular + (1 − E_dielectric(v)) × lerp(f_diffuse, f_transmission, transmission_weight)
```

so light the interface reflects is never transmitted, as for the diffuse lobe today. The transmitted lobe has the interface's roughness (`specular_roughness`, and its anisotropy) and IOR, so rough glass is a blurred, refracted view of what is behind it.

| Parameter | Range, default | Meaning |
|---|---|---|
| `transmission_weight` | 0–1, 0 | The fraction of the dielectric body that is transmissive rather than diffuse. |
| `transmission_color` | color, white | With `transmission_depth` 0, a tint applied to transmitted light at the surface. Above 0, the color light has after travelling that depth inside the medium, which sets its absorption (see step 4). |
| `transmission_depth` | ≥ 0, 0 | The distance at which transmitted light has `transmission_color`; 0 means a tint rather than a medium. A length: see [Length units](#length-units). |
| `geometry_thin_walled` | bool, false | The surface is a thin shell with the same medium on both sides: light passing through is not bent (the two interfaces cancel) and travels no distance inside. Already stored since tier 1. |

`transmission_scatter`, `transmission_scatter_anisotropy` and the dispersion parameters are left out, as unused layers were in earlier tiers, until something implements them.

#### Mapping glTF

| glTF | OpenPBR | Notes |
|---|---|---|
| `KHR_materials_transmission` `transmissionFactor`, texture (R) | `transmission_weight` | A new texture slot. |
| `KHR_materials_volume` `attenuationColor` | `transmission_color` | |
| `KHR_materials_volume` `attenuationDistance` | `transmission_depth` | glTF's default, infinity (no absorption), becomes depth 0 with a white color. |
| `KHR_materials_volume` absent, or `thicknessFactor` 0 | `geometry_thin_walled` true | glTF's rule: without a volume, a transmissive surface is thin-walled. |
| `KHR_materials_volume` `thicknessFactor`, texture (G) | engine setting | OpenPBR has no thickness (see below). |
| `KHR_materials_ior` | `specular_ior` | Already imported. |

**glTF tints transmission by the base color; OpenPBR does not.** In glTF, light through a transmissive surface is multiplied by `baseColor`; in OpenPBR, `base_color` is the diffuse body's color, which transmission replaces, and the tint is `transmission_color`. So the importer folds glTF's base color into `transmission_color` when the material has no volume, or a volume with no absorption (`transmission_depth` 0, a tint). With both a non-white base color and absorption, OpenPBR cannot express both; the importer keeps the absorption, multiplies the base color into `transmission_color`, and logs the approximation. The Khronos sample assets with volumes use a white base color, so this case should be rare.

**Thickness is an engine setting.** OpenPBR is defined for renderers that trace rays through real geometry, so it has no thickness: the distance travelled inside comes from the mesh. A rasteriser shading one surface does not know where the ray leaves, so, like glTF, it needs a thickness, in the mesh's own space, which the importer takes from `thicknessFactor` times the texture's G channel. It lives with the engine's other non-OpenPBR settings (alpha mode, cut-off), not under an OpenPBR name: `MaterialAsset::transmissionThickness`, and `thickness` in the `.pkmat` file's engine settings. A transmissive material without one, authored in the editor, is treated as thin-walled until it is given one.

#### Steps

1. **Material data and files.**
   - `MaterialAsset` gains `transmissionWeight`, `transmissionColor`, `transmissionDepth` and `transmissionThickness`, and a transmission weight texture and a thickness texture. `.pkmat` version 2 gains them as optional fields, off at their defaults, as tier 2's layers were: every existing file keeps its meaning.
   - The importers map `KHR_materials_transmission` and `KHR_materials_volume` as above. FBX has no standard transmission; ufbx's physically based `transmission_*` maps are imported if present, as tier 2 did for coat.
   - The material editor shows a Transmission group, and enables `geometry_thin_walled`, which has had no effect until now.
2. **Drawing transmissive surfaces after the copy.** A material with `transmission_weight` above 0 gets a new feature bit (`MaterialFeature`, `MATERIAL_FEATURE_TRANSMISSION`) and is drawn with the blended surfaces, back to front, whatever its alpha mode: it must be drawn after the scene copy, and must not write depth, or the surfaces behind it would not be in the copy, and blended surfaces behind it would be hidden. `GpuMaterial::isBlended` becomes "drawn in the blended pass". It still blends by `geometry_opacity`: the shader's output is the surface's full appearance (reflection plus what is seen through it), and opacity mixes that with the HDR target as before, which is what opacity means in OpenPBR (the fraction of the surface that is there at all).
3. **Refraction.** In `Model.slang`, for a transmissive pixel at world position *P* with normal *N*, view direction *V* (towards the eye) and relative IOR η = 1 / `specular_ior` (from air into the medium):
   - The refracted direction is *T* = `refract(−V, N, η)`. Total internal reflection cannot happen entering a denser medium, so *T* always exists.
   - **Thick surfaces:** the ray is assumed to leave the object at *P* + *T* × *d*, with *d* the thickness in world space: `transmissionThickness` times the model matrix's scale along the normal. That point is projected with the frame's view-projection into the scene copy's texture coordinates, and the copy is sampled there. This is glTF's model, and the Khronos sample viewer's: the second interface, where the ray leaves, is ignored, so a solid glass sphere bends light once rather than twice, and looks like a thick lens rather than a ball.
   - **Thin-walled surfaces:** no offset. The copy is sampled at the pixel's own position, so only the roughness blurs what is behind.
   - **Blur by roughness:** the copy's level is chosen from the transmitted lobe's width. The starting point is the Khronos sample viewer's heuristic, `lod = log2(width) × r × clamp(2 × ior − 2, 0, 1)` with *r* the perceptual roughness, clamped to the chain's last level: an interface with an IOR near 1 barely bends light, so it barely blurs it, however rough. Every level of the chain is twice as blurred as the one before, so the level grows with the logarithm of the blur width. The heuristic ignores how far behind the surface the background is (a rough pane blurs a distant view more than a near one) and anisotropy. Comparing with the Khronos viewer on `TransmissionRoughnessTest` decides whether it is good enough or needs the distance to the background, which would need the depth buffer copied too.
   - **Weighting:** the sample, attenuated (below), is weighted like the diffuse lobe it replaces: by the transmission weight, by (1 − `base_metalness`), and by (1 − *E_dielectric(v)*), the light the interface did not reflect; then by what the coat and fuzz let through, as for the rest of the base (see [How the lobes combine](Lighting.md#how-the-lobes-combine)). The coat's absorption applies once, on the way out, rather than twice. The transmitted light needs no exposure: the copy is already exposed. `EvaluateTransmissionWeight(E, ...)` goes beside the other lobes in `Pbr.slang`, pure as they are; sampling the copy stays in `Model.slang`, as texture sampling does.
   - **Punctual lights are not transmitted.** A light behind the glass is seen through it only if it is in the copy (the sun's disc in the sky, an emissive surface); the BTDF's response to each punctual light (a highlight on the far side of a rough pane, say) is left out. The Khronos viewer includes it, and it can be added later as a lobe of its own.
4. **Absorption (Beer–Lambert).** Light travelling a distance *d* through a medium with extinction coefficient σ keeps exp(−σ *d*) of itself, per channel. OpenPBR defines σ through the color light has at depth *D* = `transmission_depth`: exp(−σ *D*) = `transmission_color`, so σ = −ln(`transmission_color`) / *D*, and the transmittance after any distance is
   ```
   T(d) = exp(−σ d) = transmission_color ^ (d / D)
   ```
   which is 1 at *d* = 0 and `transmission_color` at *d* = *D*: a thin sliver of tinted glass is nearly clear, a thick block deeply colored. With *D* = 0 the color is a plain tint, applied once. Thin-walled surfaces travel no distance, so they use the plain tint too. For thick surfaces, *d* is the thickness the refraction step used. A color channel of 0 is clamped slightly above it, so the logarithm stays finite.
5. **Editor and checks.** The editor's viewport shows transmission like any other material; nothing else changes there. Reference scenes are below.
6. **Dispersion,** last and only if wanted: the copy sampled three times, with one IOR per channel from `transmission_dispersion_abbe_number`. It triples the samples for a subtle effect.

#### What is approximated

Each of these is a known artefact of refracting through a screen-space copy, shared with the engines that do it the same way. They are documented in [Scene colour](SceneRenderer.md#scene-colour) and would be listed again in Lighting.md:

- **Nothing behind other transparent surfaces.** The copy holds the opaque scene and the sky only. A glass seen through another glass is missing, as are particles and blended surfaces behind water. Copying again between transmissive surfaces would fix it, at a copy per layer.
- **Nothing off screen.** A ray refracted out of the screen reads its edge, which smears near the borders. Fading the refraction towards no offset near the edges hides it, at the cost of accuracy there.
- **Things in front leak in.** The copy includes what is in front of the surface, and a large offset can sample it, so a nearby object seems to be inside the glass. Rejecting samples whose depth is nearer than the surface would fix it; that needs the depth buffer copied with the colour.
- **One interface, a fixed thickness.** The exit interface is ignored and the thickness is a per-material constant (or texture), not the real distance through the mesh.
- **No light from punctual lights through the surface** (step 3).
- **The blur ignores the distance to the background** (step 3).

#### Length units

Decided (2026-11-21): **metres everywhere**, in `.pkmat` files, in the engine and in the shader. Confirmed against the specification (v1.1.2, its Metadata section): it gives lengths in centimetres unless a unit is given, "If no unit is given, the length is assumed to be in centimeters". So a `.pkmat` `transmission_depth` is the specification's value divided by 100. Two lengths are involved: `transmission_depth` (and `subsurface_radius` later), which OpenPBR defines, and the engine's thickness, which glTF gives in the mesh's units, metres.

The engine, glTF and the physics all work in metres, so imported values need no conversion and the editor shows the units the rest of the editor uses. The alternative, centimetres in `.pkmat` files to match the specification and metres inside the engine, would make every reader of a file remember which unit each length has. Exchanging OpenPBR files with other tools is not a goal (see [Not in this plan](#not-in-this-plan)).

The cost: a `.pkmat` value under an OpenPBR name differs from the specification's by a factor of 100. `MaterialFile.h` and the editor's tooltips say so.

#### Tests

- **File tests:** the new fields round-trip; out-of-range values (weight outside 0–1, a negative depth or thickness) are refused; a version 2 file without them still loads, with transmission off.
- **Import tests:** a glTF material with `KHR_materials_transmission` alone is thin-walled, with its base color folded into `transmission_color`; one with `KHR_materials_volume` gets its depth, color and thickness, and is not thin-walled; a `thicknessFactor` of 0 makes it thin-walled; an infinite attenuation distance gives a depth of 0.
- **White furnace:** in `PbrFurnaceTests.cpp`, a non-absorbing, fully transmissive dielectric (`transmission_weight` 1, white `transmission_color`) under uniform white light must reflect and transmit exactly the light it receives: its reflectance plus its transmission weight must be 1 at every roughness, IOR and view angle, alone and under a coat and fuzz. The transmission weight is a pure function (step 3), so the harness can call it as it calls the lobes.
- **Absorption:** in the same harness, the Beer–Lambert function gives 1 at distance 0, `transmission_color` at the depth, its square at twice the depth, and the plain tint when the depth is 0.
- **Reference scenes,** from the Khronos glTF sample assets, checked by eye against the Khronos sample viewer and recorded in Lighting.md: `TransmissionTest` (weight and texture), `TransmissionRoughnessTest` (the blur), `TransmissionThinwallTest` (thin-walled against thick), `AttenuationTest` and `DragonAttenuation` (absorption), `IORTestGrid` (refraction by IOR), and `MosquitoInAmber` as a whole-scene check. The limits above are expected; anything else is a bug.
- **The scene copy itself** is checked by a temporary debug material, as when it was built: a blended material that shows the copy, shifted, at a level chosen by roughness, which must show the scene behind it unflipped, sharp at roughness 0 and blurrier with each step.

## Shader structure

- **One shader, with per-material feature flags**, not a permutation per combination of layers. `MaterialConstants` gains a bit mask (coat, fuzz, anisotropy, thin film), and each layer's code is skipped behind a branch on it. The branch is uniform across a draw, so the GPU does not diverge, and the cost is a few instructions for an unused layer. Permutations would save those instructions, but multiply pipeline count and compile time, and add a permutation system, which is not justified until profiling says so.
- **Each lobe a function**, `EvaluateCoat`, `EvaluateFuzzLobe` and so on, each with its albedo function beside it, combined in one place in the order the specification gives (`EvaluateReflectance`). That function is the shader's version of the specification's layering formula, and should read like it.
- **Lobes are pure** (decided 2026-11-20). Each lobe's evaluate and albedo functions take only directions and resolved parameters, with any albedo they need passed in, and never sample textures, lookup tables or environment maps, or read constant buffers. Raster-only approximations (the split-sum lookup, the prefiltered environment, the bent reflection vector for anisotropy) live in the table lookups and environment lighting, and pass their results in. The reason: the same lobes should serve an optional path tracer later, as a reference renderer, with sampling and pdf functions beside each evaluate function. The white furnace test already calls them that way.
- **Tables** are generated on the GPU at startup alongside the existing split-sum table (`Ibl.slang`), possibly including a dedicated table for multiple scattering if the split-sum table proves not precise enough. Tier 2 needed none (see above).
- **Texture slots** follow the glTF textures that are supported, one per textured parameter. A material using every tier 2 layer needs about a dozen textures. That is fine with the current per-material descriptor set; bindless textures are a separate decision, for when draw counts require it.

## Testing

- **White furnace tests**, which the specification lists as the check for energy conservation. A white, non-absorbing material under uniform white light must reflect exactly that light, whatever its roughness, anisotropy, coat or fuzz; any layer losing or gaining energy shows up as a sphere darker or brighter than the background. Done in tier 2: `tests/Renderer/PbrFurnaceTests.cpp` runs the shader's own functions in a compute shader, integrates each material's albedo numerically, and compares it with environment lighting's result and with 1, for base, coat-over-base and fuzz-over-base materials, with and without anisotropy and thin film (see [Checking it](Lighting.md#checking-it)). It is skipped when no GPU is available, so tests still run headless. Testing the real shader code is the point: a CPU copy of the formulas would test the copy.
- **Reference scenes**, from the Khronos glTF sample assets: `MetalRoughSpheres` (step 0 and tier 1), `ClearCoatTest`, `SheenChair`, `IridescenceLamp`, `CompareAnisotropy`, `IORTestGrid`. Checked by eye against the Khronos sample viewer, which implements the same extensions, and recorded in [Lighting.md](Lighting.md) as the current reference scenes are.
- **File tests:** version 2 `.pkmat` files round-trip; out-of-range values are refused; version 1 files are refused with a message saying why. Done in tier 1, with tests of the glTF mapping (index of refraction, emission's conversion to nits).
- The white furnace harness was not written in tier 1. Tier 1's formulas were checked numerically instead, outside the engine (EON's albedo against its integrated BRDF, F82-tint against Schlick's, the dielectric against `KHR_materials_specular`'s), which tests a copy of the formulas, not the shader. The tier 2 harness now covers tier 1's lobes too.

## Decisions

Decided on 2026-11-20, except where noted.

- **File parameter names: the specification's.** `.pkmat` files use the specification's names exactly (`base_color`, `specular_roughness`), so a file can be read against the specification, although the engine's other JSON uses camelCase. C++ fields stay camelCase (`baseColor`) per AGENTS.md. The alternative, camelCase everywhere, would be more consistent but make every name a translation.
- **Emission in nits.** OpenPBR's `emission_luminance` is in nits (cd/m²). The engine currently adds emission after exposure, relative to display white, so an emissive factor of 1 shows as white at any exposure. Tier 1 switches to nits, making emission physical and consistent with lights and the sky (`Intensity`); glTF's unitless emission gets a documented conversion factor. Emissive surfaces then respond to exposure like everything else. Done in tier 1: the factor, `GltfEmissionLuminance`, is 1.2 × 2¹⁵ ≈ 39,000 nits, display white at the default exposure of EV100 15, so imported models look as before in the default lighting (see [Emission](Lighting.md#emission)).
- **Version 1 material files: refused.** Decided while implementing tier 1, replacing the plan to convert them: few existed, and the user deletes them.
- **Coat darkening: 0 on glTF import, 1 when authored.** glTF's clearcoat has no darkening, so importing with `coat_darkening = 0` matches other glTF viewers. Materials made in the editor start with OpenPBR's default of 1, which is more realistic.
- **Length units in tier 3: metres.** `transmission_depth` and `subsurface_radius` are stored and used in metres, like every other length in the engine, even where the specification uses another unit. See [Length units](#length-units).
- **Color space: linear Rec.709.** OpenPBR recommends ACEScg for exchange. The engine keeps rendering in linear Rec.709 (sRGB primaries): ACEScg is metadata for exchanging OpenPBR files, which the engine does not do.

## Not in this plan

- MaterialX or USD import. glTF stays the interchange format.
- Material graphs. The node graph framework may later drive materials, but OpenPBR's fixed parameter set does not need one.
- Changes to the renderer's architecture beyond tier 3's prerequisites.
