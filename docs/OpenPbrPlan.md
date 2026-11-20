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
| `KHR_materials_transmission`, `KHR_materials_volume` | `transmission_weight`, `transmission_color`, `transmission_depth` | Tier 3. |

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

Big, because each one needs renderer features that do not exist yet, rather than shading alone:

- **Prerequisites:** an HDR render target with a separate tone mapping pass (listed under "Not yet done" in [Lighting.md](Lighting.md)), and a transparency pass that can read the scene behind a surface.
- **Transmission:** refraction through rough glass and water, sampling a blurred copy of the opaque scene; `transmission_color` and `transmission_depth` for absorption; thin-walled surfaces for leaves and paper; dispersion last, if at all.
- **Subsurface:** a screen-space diffusion pass (separable, as in Jimenez et al. 2015) for skin, wax and marble, with `subsurface_color` as plain diffuse until it exists, as the specification allows.
- **Volume scattering** inside transmissive objects (`transmission_scatter`) is the least likely to be worth it in real time.

Tier 3 is scheduled after the HDR target and transparency work, and planned in detail then.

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
- **Length units in tier 3: open.** OpenPBR gives `transmission_depth` and `subsurface_radius` in centimetres; the engine works in metres. Decided with tier 3.
- **Color space: linear Rec.709.** OpenPBR recommends ACEScg for exchange. The engine keeps rendering in linear Rec.709 (sRGB primaries): ACEScg is metadata for exchanging OpenPBR files, which the engine does not do.

## Not in this plan

- MaterialX or USD import. glTF stays the interchange format.
- Material graphs. The node graph framework may later drive materials, but OpenPBR's fixed parameter set does not need one.
- Changes to the renderer's architecture beyond tier 3's prerequisites.
