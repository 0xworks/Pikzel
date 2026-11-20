// Physically based shading: the OpenPBR Surface material model's base and specular layers,
// punctual lights, image-based lighting from the environment, emission and tone mapping.
//
// This module holds the shading maths and nothing about resource binding, so it can be read
// (and later reused) on its own. Model.slang binds the data and calls into it. See
// docs/Lighting.md for the reasoning behind each piece, and the OpenPBR specification
// (https://academysoftwarefoundation.github.io/OpenPBR/, v1.1.2) for the model itself.
//
// OpenPBR describes a surface as a stack of layers. This file implements the bottom of the
// stack, the base: a mix, by metalness, of a metal and a dielectric, where the dielectric is a
// glossy specular interface over a diffuse body. Each lobe is a function of its own
// (EvaluateDielectricSpecular, EvaluateMetalSpecular, EvaluateDiffuse), each with its
// directional albedo beside it, and EvaluateBrdf combines them as the specification's layering
// does. The coat, fuzz and thin-film layers will slot in there, each on top of what is below.
//
// The specification allows approximations that trade accuracy for speed. The ones made here
// are the standard real-time ones: Schlick's Fresnel, GGX with a split-sum table for
// environment light, and albedo scaling for layering; each is described where it is made.
//
// Units: light arrives as illuminance E, in lux. A surface lit by E reflects radiance
// L = BRDF * E * cos(theta), in candela per square metre (nits), where theta is the angle
// between the surface normal and the light. Emission is in nits too. Camera exposure
// (applied by the caller) turns radiance into a display value.

static const float PI = 3.14159265358979;

// ------------------------------------------------------------------------------------
// Surface
// ------------------------------------------------------------------------------------

// A material, evaluated at one point: OpenPBR's parameters, named as in the specification
// but in camelCase (see MaterialData in ModelData.h for each one's meaning and range).
struct Surface {
   // Base.
   float baseWeight;
   float3 baseColor;
   float baseMetalness;
   float baseDiffuseRoughness;
   // Specular.
   float specularWeight;
   float3 specularColor;
   float specularRoughness;
   float specularIor;
   // Emission: emission_color times emission_luminance, in nits.
   float3 emission;
   // The surface normal (geometry_normal, after normal mapping), pointing out of the surface.
   // Normalised.
   float3 normal;
};

// Roughness squared, the "alpha" the microfacet functions use. Squaring makes the authored
// value perceptually linear: equal steps in roughness look like equal steps in blur. OpenPBR
// defines alpha the same way.
//
// Perfectly smooth surfaces are not allowed. A punctual light is infinitely small, so its
// reflection in a mirror is a single infinitely bright point that aliases and flickers. A
// small minimum roughness spreads it out a little. 0.045 is the value Filament uses, which
// keeps alpha comfortably above zero in 16-bit floats too.
static const float MIN_ROUGHNESS = 0.045;

float GetAlpha(Surface surface) {
   const float roughness = clamp(surface.specularRoughness, MIN_ROUGHNESS, 1.0);
   return roughness * roughness;
}

// ------------------------------------------------------------------------------------
// Microfacet specular reflection
// ------------------------------------------------------------------------------------
//
// Both specular lobes, the dielectric's and the metal's, are Cook-Torrance microfacet models.
// The surface is treated as a mass of tiny mirror facets, oriented randomly about the normal.
// Only the facets whose normal is the half vector H (halfway between the view and light
// directions) reflect light from the light into the eye:
//
//    f_specular = D(H) * G(L, V) * F(V, H) / (4 * (N.L) * (N.V))
//
//  - D, the normal distribution function, is the density of facets facing H;
//  - G, the geometric attenuation, is the fraction of those facets neither hidden from the
//    light (shadowing) nor from the eye (masking) by other facets;
//  - F, the Fresnel term, is how much light each facet reflects rather than refracts. It is
//    all that differs between a dielectric and a metal.
//
// G and the denominator are combined into one visibility term, V = G / (4 (N.L) (N.V)),
// which is cheaper to evaluate and avoids dividing by zero at grazing angles.

// GGX (Trowbridge-Reitz) normal distribution, which OpenPBR specifies. Compared with older
// models such as Blinn-Phong it has a long tail, which gives highlights the soft glow around
// a bright core that real materials show.
float DistributionGgx(float nDotH, float alpha) {
   const float alpha2 = alpha * alpha;
   const float d = nDotH * nDotH * (alpha2 - 1.0) + 1.0;
   return alpha2 / (PI * d * d);
}

// Smith's height-correlated masking-shadowing function for GGX, already divided by
// 4 (N.L) (N.V) (Heitz 2014, "Understanding the Masking-Shadowing Function in
// Microfacet-Based BRDFs"). "Height-correlated" accounts for a facet that is high up being
// likely to be visible from both directions, which the simpler separable form ignores and
// so darkens rough surfaces slightly too much.
float VisibilitySmithGgxCorrelated(float nDotV, float nDotL, float alpha) {
   const float alpha2 = alpha * alpha;
   const float lambdaV = nDotL * sqrt(nDotV * nDotV * (1.0 - alpha2) + alpha2);
   const float lambdaL = nDotV * sqrt(nDotL * nDotL * (1.0 - alpha2) + alpha2);
   return 0.5 / (lambdaV + lambdaL);
}

// D * V: the microfacet lobe without its Fresnel term, which the dielectric and the metal
// share.
float EvaluateMicrofacetLobe(float nDotH, float nDotV, float nDotL, float alpha) {
   return DistributionGgx(nDotH, alpha) * VisibilitySmithGgxCorrelated(nDotV, nDotL, alpha);
}

// Schlick's approximation of Fresnel reflectance: f0 head on (mu = 1), rising to f90 at
// grazing angles (mu = 0), where mu is the cosine of the angle between the light and the
// facet's normal.
float FresnelSchlick(float f0, float f90, float mu) {
   return f0 + (f90 - f0) * pow(1.0 - mu, 5.0);
}

float3 FresnelSchlick(float3 f0, float3 f90, float mu) {
   return f0 + (f90 - f0) * pow(1.0 - mu, 5.0);
}

// ------------------------------------------------------------------------------------
// The split-sum table: specular albedo
// ------------------------------------------------------------------------------------
//
// Several things below need a specular lobe's directional albedo: the fraction of the light
// arriving from all directions that the lobe reflects towards the eye. Environment lighting
// uses it as the lobe's response to a uniform environment, layering uses it to say how much
// light a layer lets through to the one below, and multiple scattering uses it to say how
// much light single scattering loses.
//
// The split-sum lookup table (see IntegrateBrdf in Ibl.slang) holds it for every N.V and
// roughness, for a white Fresnel-weighted lobe, split by Fresnel's terms so that any f0 and
// f90 can be applied afterwards. Schlick's Fresnel is f0 (1 - Fc) + f90 Fc, with
// Fc = (1 - V.H)^5, so the albedo is
//
//    E = f0 * A + f90 * B,     A = integral of f (1 - Fc) / F cos,  B = integral of f Fc / F cos
//
// The table's third channel, C, is the integral of the F82-tint correction's shape
// (see FresnelF82Tint), which the metal's albedo needs. All three depend only on N.V and
// roughness.

struct SpecularAlbedoTable {
   float a;
   float b;
   float c;
};

// The albedo of a lobe with Schlick's Fresnel from f0 to f90.
float GetSchlickAlbedo(float f0, float f90, SpecularAlbedoTable table) {
   return f0 * table.a + f90 * table.b;
}

float3 GetSchlickAlbedo(float3 f0, float3 f90, SpecularAlbedoTable table) {
   return f0 * table.a + f90 * table.b;
}

// ------------------------------------------------------------------------------------
// Multiple scattering
// ------------------------------------------------------------------------------------
//
// The microfacet BRDF counts light that reflects off one facet straight towards the eye.
// On a rough surface, much of the light leaving a facet hits another facet before it
// escapes, and the BRDF simply drops it: it models single scattering only. So a material
// of perfectly reflecting facets, which should reflect all the light that reaches it,
// reflects less and less as it gets rougher, and rough metals come out too dark.
//
// How much single scattering keeps is in the split-sum table. For facets that reflect
// everything (f0 = f90 = 1), A + B is the fraction of light single scattering reflects
// towards this view direction at this roughness, its directional albedo E_ss. The missing
// 1 - E_ss is what bounces more than once.
//
// Turquin 2019 ("Practical multiple scattering compensation for microfacet models") puts
// it back by scaling the specular lobe, assuming the multiply scattered light leaves in
// roughly the same shape:
//
//    f_specular * (1 + f0 * (1 / E_ss - 1))
//
// For facets that reflect everything this is f_specular / E_ss, which restores exactly the
// lost light. Facets that reflect only f0 lose part of the light at every extra bounce, so
// the gain is smaller, and it is tinted by f0: rough gold becomes more saturated, as real
// rough metals look. Smooth surfaces have E_ss close to 1 and barely change.
//
// Each lobe is compensated with its own f0: the dielectric's from its index of refraction,
// the metal's from its color. The same factors are applied to environment lighting and to
// punctual lights, so a surface lit by both stays consistent. Fdez-Aguera 2019 is an
// alternative for environment lighting that models the extra bounces as diffuse light, but
// it is a different formula with a different assumption, and would make the two kinds of
// light disagree slightly. Kulla and Conty 2017 is more accurate, but needs further tables
// for little visible gain.

// The scale factor for a specular lobe with reflectance f0 that adds back multiply scattered
// light.
float GetSpecularEnergyCompensation(float f0, SpecularAlbedoTable table) {
   const float singleScatteringAlbedo = max(table.a + table.b, 1e-4);
   return 1.0 + f0 * (1.0 / singleScatteringAlbedo - 1.0);
}

float3 GetSpecularEnergyCompensation(float3 f0, SpecularAlbedoTable table) {
   const float singleScatteringAlbedo = max(table.a + table.b, 1e-4);
   return 1.0 + f0 * (1.0 / singleScatteringAlbedo - 1.0);
}

// ------------------------------------------------------------------------------------
// Dielectric specular
// ------------------------------------------------------------------------------------
//
// The dielectric's specular interface: a microfacet lobe whose Fresnel term follows from the
// index of refraction, specular_ior. Light it does not reflect enters the surface, where the
// diffuse lobe takes over (see EvaluateBrdf).

// The dielectric's reflectance at normal incidence (looking straight at the surface).
//
// Fresnel's equations give it from the ratio of the indices of refraction on the two sides,
// eta = specular_ior / 1 for a surface in air:
//
//    F0 = ((eta - 1) / (eta + 1))^2
//
// 1.5, OpenPBR's default and glTF's, gives the 4% that nearly every dielectric reflects
// head-on (water 1.33 gives 2%, diamond 2.42 gives 17%). An index below 1, a surface less
// dense than what surrounds it, such as an air bubble in water, gives the same F0 as its
// inverse; the total internal reflection it would show at grazing angles is not modelled.
//
// specular_weight scales F0. OpenPBR defines it as scaling F0 through an effective index of
// refraction, so that every angle follows, and limits the result to 1: a surface cannot
// reflect more light than arrives. A weight of 0 makes the index match the surroundings, so
// that the surface reflects nothing at all.
float GetDielectricF0(Surface surface) {
   const float ratio = (surface.specularIor - 1.0) / (surface.specularIor + 1.0);
   return min(surface.specularWeight * ratio * ratio, 1.0);
}

// The dielectric's reflectance at grazing angles.
//
// The Fresnel equations reach 1 at grazing for every index of refraction other than exactly
// the surroundings', which is why even rough, dark surfaces look shiny seen nearly edge-on.
// Schlick's form needs to be told this end point. With a specular weight of 1 or more it is
// 1. A weight below 1 scales it down with F0, so that a weight of 0 leaves no reflection at
// any angle, as OpenPBR's effective index of refraction does (the true Fresnel curve for an
// index near 1 stays near 0 until within a degree or so of grazing). At the default index of
// refraction this is the same reflection as glTF's KHR_materials_specular gives for its
// specular factor.
float GetDielectricF90(Surface surface) {
   return min(surface.specularWeight, 1.0);
}

// The dielectric specular lobe, untinted. specular_color tints it where it is used: OpenPBR
// applies the tint to the reflection seen from above only, not to the light that passes
// through the interface into the diffuse body, so the untinted lobe is what layering needs.
// It is an artist's control, not a physical one.
float EvaluateDielectricSpecular(Surface surface, float vDotH, float microfacetLobe) {
   return FresnelSchlick(GetDielectricF0(surface), GetDielectricF90(surface), vDotH) * microfacetLobe;
}

// The dielectric specular lobe's directional albedo towards the eye, untinted.
float GetDielectricSpecularAlbedo(Surface surface, SpecularAlbedoTable table) {
   return GetSchlickAlbedo(GetDielectricF0(surface), GetDielectricF90(surface), table);
}

// ------------------------------------------------------------------------------------
// Metal specular
// ------------------------------------------------------------------------------------
//
// A metal is a specular lobe alone: light that enters a metal is absorbed within a fraction of
// a wavelength, so there is no diffuse reflection. Its Fresnel curve is colored, and
// describing it needs two colors: base_color, the reflectance seen head-on, and
// specular_color, a tint near grazing angles, where real metals such as gold and copper turn
// paler or shift hue.

// The angle near which the edge tint applies: cos(theta) = 1/7, about 82 degrees, the angle
// at which the Fresnel curves of real metals dip furthest below Schlick's.
static const float F82_MU = 1.0 / 7.0;

// The metal's reflectance at normal incidence. base_weight scales it, as it scales the
// diffuse color of a dielectric.
float3 GetMetalF0(Surface surface) {
   return surface.baseWeight * surface.baseColor;
}

// The F82-tint Fresnel term (Hoffman 2019, "Fresnel Equations Considered Harmful"; Kutz et al.
// 2021, "Novel aspects of the Adobe Standard Material"), as OpenPBR defines it.
//
// Schlick's curve goes from f0 straight to white, which real metals do not quite do: their
// reflectance dips below it near 82 degrees before rising to 1. F82-tint keeps Schlick's
// curve and subtracts a bump, mu (1 - mu)^6, which is zero head-on and at grazing and peaks
// near 82 degrees. Its size is chosen so that the reflectance at 82 degrees is
// Schlick's times specular_color:
//
//    F(mu) = Schlick(mu) - mu (1 - mu)^6 / (mu82 (1 - mu82)^6) * Schlick(mu82) * (1 - tint)
//
// With a white tint the bump vanishes and this is exactly Schlick's Fresnel, so metals
// authored without an edge tint look as they always did. The tint can only darken the edge,
// never brighten it beyond Schlick's.
float3 FresnelF82Tint(float3 f0, float3 tint, float mu) {
   const float3 schlick82 = FresnelSchlick(f0, 1.0, F82_MU);
   const float shape = mu * pow(1.0 - mu, 6.0) / (F82_MU * pow(1.0 - F82_MU, 6.0));
   return max(FresnelSchlick(f0, 1.0, mu) - shape * schlick82 * (1.0 - tint), 0.0);
}

// The metal specular lobe. specular_weight scales the metal's whole reflection.
float3 EvaluateMetalSpecular(Surface surface, float vDotH, float microfacetLobe) {
   return surface.specularWeight * FresnelF82Tint(GetMetalF0(surface), surface.specularColor, vDotH) * microfacetLobe;
}

// The metal specular lobe's directional albedo towards the eye: Schlick's albedo, minus the
// bump's, whose integral is the table's C.
float3 GetMetalSpecularAlbedo(Surface surface, SpecularAlbedoTable table) {
   const float3 f0 = GetMetalF0(surface);
   const float3 schlick82 = FresnelSchlick(f0, 1.0, F82_MU);
   const float3 bumpScale = schlick82 * (1.0 - surface.specularColor) / (F82_MU * pow(1.0 - F82_MU, 6.0));
   return surface.specularWeight * max(GetSchlickAlbedo(f0, 1.0, table) - bumpScale * table.c, 0.0);
}

// ------------------------------------------------------------------------------------
// Diffuse
// ------------------------------------------------------------------------------------
//
// The dielectric's body: light that enters it scatters many times below the surface and
// leaves in all directions, colored by base_color.
//
// At base_diffuse_roughness 0 this is Lambertian, equally bright from every direction. Above
// 0 it is OpenPBR's energy-preserving Oren-Nayar model (EON; Portsmouth, Kutz and Hill 2024,
// "EON: A practical energy-preserving rough diffuse BRDF"). Oren and Nayar modelled a rough
// diffuse surface as V-shaped grooves, each Lambertian: seen from the light's side, the
// grooves facing the eye are lit, so the surface back-scatters, and it looks flatter, with
// little darkening towards its silhouette. That is the look of clay, plaster, concrete, and
// the full moon, which is as bright at its edge as in its middle.
//
// The model has two parts:
//  - f_ss, Fujii's form of Oren-Nayar (FON), light that scatters once between grooves:
//       f_ss = rho / pi * A * (1 + r * s / t)
//    where s = L.V - (N.L)(N.V) measures how far the light and eye are on the same side,
//    1 / t = 1 / max(N.L, N.V) when s > 0 and 1 otherwise, and A = 1 / (1 + (1/2 - 2/(3 pi)) r);
//  - f_ms, the light the single-scattering lobe loses to interreflection between grooves,
//    put back as a lobe shaped by what f_ss misses in each direction:
//       f_ms = rho_ms / pi * (1 - E_F(N.L)) (1 - E_F(N.V)) / (1 - <E_F>)
//    where E_F is f_ss's directional albedo for a white surface, <E_F> its average over the
//    hemisphere, and rho_ms the color of light that has bounced several times, more
//    saturated than rho, as each bounce multiplies by it again.
//
// For a white surface the two add up to an albedo of exactly 1 in every direction: like
// Lambert, and unlike Oren and Nayar's original model, EON neither loses nor gains energy.
// That is what lets it sit under the specular layer, which relies on knowing how much light
// the diffuse body returns.

// 1/2 - 2/(3 pi): Fujii's constant in A.
static const float EON_CONSTANT_A = 0.5 - 2.0 / (3.0 * PI);
// 2/3 - 28/(15 pi): the constant in <E_F>, the average albedo.
static const float EON_CONSTANT_AVERAGE = 2.0 / 3.0 - 28.0 / (15.0 * PI);

// E_F: f_ss's directional albedo for a white surface, by the polynomial fit in the EON paper
// (accurate to 0.1%), which avoids the exact form's acos and its singularity at grazing.
float GetEonSingleScatteringAlbedo(float mu, float roughness) {
   const float m = 1.0 - mu;
   const float gOverPi = m * (0.0571085289 + m * (0.491881867 + m * (-0.332181442 + m * 0.0714429953)));
   return (1.0 + roughness * gOverPi) / (1.0 + EON_CONSTANT_A * roughness);
}

// <E_F>: E_F averaged over the hemisphere, which has a closed form.
float GetEonAverageAlbedo(float roughness) {
   return (1.0 + EON_CONSTANT_AVERAGE * roughness) / (1.0 + EON_CONSTANT_A * roughness);
}

// rho_ms: the color of the multiply scattered light. It sums the light that survives each
// further bounce, a geometric series in rho (1 - <E_F>).
float3 GetEonMultipleScatteringColor(float3 rho, float averageAlbedo) {
   return rho * rho * averageAlbedo / (1.0 - rho * (1.0 - averageAlbedo));
}

// The diffuse albedo, base_weight times base_color. OpenPBR's albedo constraint makes
// base_color the diffuse lobe's albedo under the specular interface; with albedo scaling
// (see EvaluateBrdf) it is the lobe's rho as it is.
float3 GetDiffuseColor(Surface surface) {
   return surface.baseWeight * surface.baseColor;
}

// The diffuse lobe, for light from l seen from v. singleScatteringAlbedoV is
// GetEonSingleScatteringAlbedo for N.V, computed once per pixel (see SurfaceView).
float3 EvaluateDiffuse(Surface surface, float nDotL, float nDotV, float lDotV, float singleScatteringAlbedoV) {
   const float3 rho = GetDiffuseColor(surface);
   const float roughness = surface.baseDiffuseRoughness;
   // Lambertian diffuse reflects equally in all directions. The 1 / pi makes it conserve
   // energy: a white surface reflects exactly the light it receives. EON reduces to it at
   // roughness 0, apart from rounding, so it is taken exactly.
   if (roughness <= 0.0) {
      return rho / PI;
   }

   const float a = 1.0 / (1.0 + EON_CONSTANT_A * roughness);
   const float s = lDotV - nDotL * nDotV;
   const float sOverT = s > 0.0 ? s / max(max(nDotL, nDotV), 1e-4) : s;
   const float3 singleScattering = rho / PI * a * (1.0 + roughness * sOverT);

   const float averageAlbedo = GetEonAverageAlbedo(roughness);
   const float3 multipleScatteringColor = GetEonMultipleScatteringColor(rho, averageAlbedo);
   const float singleScatteringAlbedoL = GetEonSingleScatteringAlbedo(nDotL, roughness);
   const float3 multipleScattering = multipleScatteringColor / PI * (1.0 - singleScatteringAlbedoL) * (1.0 - singleScatteringAlbedoV) / max(1.0 - averageAlbedo, 1e-7);

   return singleScattering + multipleScattering;
}

// The diffuse lobe's directional albedo towards v: rho E_F + rho_ms (1 - E_F). For a white
// surface it is 1.
float3 GetDiffuseAlbedo(Surface surface, float singleScatteringAlbedoV) {
   const float3 rho = GetDiffuseColor(surface);
   const float roughness = surface.baseDiffuseRoughness;
   if (roughness <= 0.0) {
      return rho;
   }
   const float3 multipleScatteringColor = GetEonMultipleScatteringColor(rho, GetEonAverageAlbedo(roughness));
   return rho * singleScatteringAlbedoV + multipleScatteringColor * (1.0 - singleScatteringAlbedoV);
}

// ------------------------------------------------------------------------------------
// Layering
// ------------------------------------------------------------------------------------
//
// OpenPBR combines layers by albedo scaling: a layer over a substrate gives
//
//    f = f_top + (1 - E_top(v)) * f_substrate
//
// where E_top(v) is the top layer's directional albedo towards the eye. The light the top
// layer reflects never reaches the substrate, so the substrate is scaled down by it, and
// energy is conserved without simulating light bouncing between the layers. It is the form
// the specification recommends; it is not reciprocal (swapping l and v changes it), which
// does not matter for rendering with lights and environment maps.
//
// The base is two such stacks, mixed by metalness:
//
//    f_base = lerp(f_dielectric_specular * specular_color + (1 - E_dielectric(v)) * f_diffuse,
//                  f_metal_specular,
//                  base_metalness)
//
// Everything about the view that this needs, which does not depend on the light, is
// computed once per pixel, in SurfaceView, and shared by every light and the environment.

struct SurfaceView {
   // Towards the eye, normalised.
   float3 v;
   float nDotV;
   SpecularAlbedoTable table;
   // Each specular lobe's multiple scattering compensation (see
   // GetSpecularEnergyCompensation).
   float dielectricCompensation;
   float3 metalCompensation;
   // E_dielectric(v): the dielectric specular lobe's albedo towards the eye, untinted and with
   // multiple scattering, which the diffuse lobe does not receive.
   float dielectricAlbedo;
   // E_F(N.V) for the diffuse lobe (see GetEonSingleScatteringAlbedo).
   float diffuseSingleScatteringAlbedo;
};

// table is the split-sum table looked up for this surface and v (see LookUpSpecularAlbedo).
SurfaceView PrepareSurfaceView(Surface surface, float3 v, SpecularAlbedoTable table) {
   SurfaceView view;
   view.v = v;
   // Clamping N.V away from zero avoids a division by zero in the visibility term where
   // interpolated normals face slightly away from the eye, at silhouettes.
   view.nDotV = max(dot(surface.normal, v), 1e-4);
   view.table = table;
   view.dielectricCompensation = GetSpecularEnergyCompensation(GetDielectricF0(surface), table);
   view.metalCompensation = GetSpecularEnergyCompensation(GetMetalF0(surface), table);
   view.dielectricAlbedo = saturate(GetDielectricSpecularAlbedo(surface, table) * view.dielectricCompensation);
   view.diffuseSingleScatteringAlbedo = GetEonSingleScatteringAlbedo(view.nDotV, surface.baseDiffuseRoughness);
   return view;
}

// The full BRDF for light arriving from direction l (towards the light) and leaving towards
// the eye: OpenPBR's base layer, combined as described above.
float3 EvaluateBrdf(Surface surface, SurfaceView view, float3 l) {
   const float3 n = surface.normal;
   const float3 h = normalize(view.v + l);
   const float nDotL = saturate(dot(n, l));
   const float nDotH = saturate(dot(n, h));
   const float vDotH = saturate(dot(view.v, h));
   const float microfacetLobe = EvaluateMicrofacetLobe(nDotH, view.nDotV, nDotL, GetAlpha(surface));

   const float3 dielectricSpecular = surface.specularColor * EvaluateDielectricSpecular(surface, vDotH, microfacetLobe) * view.dielectricCompensation;
   const float3 diffuse = EvaluateDiffuse(surface, nDotL, view.nDotV, dot(l, view.v), view.diffuseSingleScatteringAlbedo);
   const float3 dielectric = dielectricSpecular + (1.0 - view.dielectricAlbedo) * diffuse;

   const float3 metal = EvaluateMetalSpecular(surface, vDotH, microfacetLobe) * view.metalCompensation;

   return lerp(dielectric, metal, surface.baseMetalness);
}

// ------------------------------------------------------------------------------------
// Emission
// ------------------------------------------------------------------------------------

// The light the surface emits, in nits, which is exposed with the light it reflects. The
// coat and fuzz layers, when they exist, will absorb part of it on its way out.
float3 EvaluateEmission(Surface surface) {
   return surface.emission;
}

// ------------------------------------------------------------------------------------
// Punctual lights
// ------------------------------------------------------------------------------------

static const uint LIGHT_TYPE_DIRECTIONAL = 0;
static const uint LIGHT_TYPE_POINT = 1;
static const uint LIGHT_TYPE_SPOT = 2;

// One light, in world space, as the CPU prepares it (see GpuLight in GpuLight.h). 64 bytes.
struct Light {
   float3 position;
   // 1 / range, or 0 for unlimited range. Point and spot lights only.
   float inverseRange;
   // The direction the light shines in. Directional and spot lights only. Normalised.
   float3 direction;
   uint type;
   // Color times intensity: illuminance in lux for directional lights, luminous intensity
   // in candela for point and spot lights.
   float3 intensity;
   // Spot lights only: the cone falloff as a linear function of the cosine of the angle from
   // the axis, attenuation = saturate(cosAngle * spotScale + spotOffset)^2, precomputed from
   // the inner and outer angles.
   float spotScale;
   float spotOffset;
   // Spot and point lights only: which shadow map is the light's, for shaders that have
   // shadow maps (see Model.slang). Shading here does not use it.
   uint shadowIndex;
};

// How a light reaches one point: the direction towards it, and the illuminance it
// produces on a surface facing it.
struct LightSample {
   float3 directionToLight;
   float3 illuminance;
};

// The inverse-square law: the light from a point spreads over a sphere whose area grows
// with the square of the distance.
//
// Real lights never reach zero, so a light's influence would have no end. glTF lets a
// light give a range, and recommends multiplying by a window function that brings it
// smoothly to zero there (from Karis 2013, "Real Shading in Unreal Engine 4"). With no
// range, the window is 1 everywhere.
//
// The distance is kept above 1 cm, because a surface touching a point light would
// otherwise receive infinite light.
float DistanceAttenuation(float distanceSquared, float inverseRange) {
   const float ratio2 = distanceSquared * inverseRange * inverseRange;
   const float window = saturate(1.0 - ratio2 * ratio2);
   return window * window / max(distanceSquared, 1e-4);
}

// Full intensity inside the inner cone, smoothly falling to zero at the outer cone. The
// falloff is interpolated in cosines rather than angles, which avoids acos per pixel; the
// square makes the edge softer.
float SpotAttenuation(Light light, float3 directionToLight) {
   const float cosAngle = dot(light.direction, -directionToLight);
   const float t = saturate(cosAngle * light.spotScale + light.spotOffset);
   return t * t;
}

LightSample SampleLight(Light light, float3 position) {
   LightSample sample;
   if (light.type == LIGHT_TYPE_DIRECTIONAL) {
      sample.directionToLight = -light.direction;
      sample.illuminance = light.intensity;
      return sample;
   }

   const float3 toLight = light.position - position;
   const float distanceSquared = dot(toLight, toLight);
   sample.directionToLight = toLight * rsqrt(max(distanceSquared, 1e-8));
   float attenuation = DistanceAttenuation(distanceSquared, light.inverseRange);
   if (light.type == LIGHT_TYPE_SPOT) {
      attenuation *= SpotAttenuation(light, sample.directionToLight);
   }
   // Candela over square metres is lux.
   sample.illuminance = light.intensity * attenuation;
   return sample;
}

// The radiance a surface reflects towards the eye from one light. The cosine factor, N.L, is
// how much the light spreads out over a surface it hits at an angle (Lambert's cosine law).
float3 ShadeLight(Surface surface, SurfaceView view, float3 position, Light light) {
   const LightSample sample = SampleLight(light, position);
   const float nDotL = saturate(dot(surface.normal, sample.directionToLight));
   if (nDotL <= 0.0) {
      return float3(0.0);
   }
   return EvaluateBrdf(surface, view, sample.directionToLight) * sample.illuminance * nDotL;
}

// ------------------------------------------------------------------------------------
// Image-based lighting
// ------------------------------------------------------------------------------------
//
// Light from the environment: every direction around the surface, not just the punctual
// lights. Integrating it per pixel would be far too slow, so most of the work is done once,
// when the environment is loaded (see Ibl.slang), leaving three lookups here.

// The textures image-based lighting reads. Made by Environment.cpp.
struct EnvironmentMaps {
   // Irradiance / pi for each normal direction.
   TextureCube irradiance;
   // The environment prefiltered by the specular lobe: mip level 0 for a mirror, the last
   // level for fully rough.
   TextureCube specular;
   uint specularMipCount;
   // The split-sum table, by N.V (across) and roughness (down): A in red, B in green and C in
   // blue (see SpecularAlbedoTable).
   Texture2D brdfLookupTable;
   // The cubes are made in the environment's own space, and its entity turns it in the
   // world, so directions are turned back into that space before looking them up. A
   // rotation, so it is the transpose of the entity's.
   float3x4 worldToEnvironment;
   // The cubes hold relative values: this makes them luminance.
   float intensity;
   SamplerState linearSampler;
};

// The split-sum table for this surface seen from v. Looked up once per pixel: environment
// lighting, layering and multiple scattering all use it (see SurfaceView).
SpecularAlbedoTable LookUpSpecularAlbedo(Surface surface, float3 v, EnvironmentMaps maps) {
   const float nDotV = max(dot(surface.normal, v), 1e-4);
   const float3 abc = maps.brdfLookupTable.SampleLevel(maps.linearSampler, float2(nDotV, surface.specularRoughness), 0.0).rgb;
   SpecularAlbedoTable table;
   table.a = abc.x;
   table.b = abc.y;
   table.c = abc.z;
   return table;
}

float3 ShadeEnvironment(Surface surface, SurfaceView view, EnvironmentMaps maps, float occlusion) {
   const float3 n = surface.normal;

   // Diffuse: the irradiance arriving around the normal, times the diffuse lobe's albedo
   // towards the eye, less what the specular interface reflects before light gets in. For
   // Lambertian diffuse this is exact. For EON it is exact in a uniform environment, where by
   // reciprocity the light a surface reflects towards the eye is its directional albedo times
   // the incoming radiance, and an approximation otherwise: it keeps EON's flatter look towards
   // the silhouette, but not its back-scattering towards a bright part of the environment.
   const float3 environmentN = mul(n, maps.worldToEnvironment).xyz;
   const float3 irradiance = maps.irradiance.SampleLevel(maps.linearSampler, environmentN, 0.0).rgb;
   const float3 diffuse = (1.0 - view.dielectricAlbedo) * GetDiffuseAlbedo(surface, view.diffuseSingleScatteringAlbedo) * irradiance;

   // Specular, by the split-sum approximation: the environment seen in the mirror direction
   // through a lobe of this roughness, times the lobe's directional albedo, as the table gives
   // it for the lobe's Fresnel term. Roughness picks the prefiltered level; levels in between
   // are interpolated, since the sampler filters between mip levels too.
   const float3 r = mul(reflect(-view.v, n), maps.worldToEnvironment).xyz;
   const float level = surface.specularRoughness * float(maps.specularMipCount - 1);
   const float3 prefiltered = maps.specular.SampleLevel(maps.linearSampler, r, level).rgb;
   const float3 dielectricSpecular = surface.specularColor * GetDielectricSpecularAlbedo(surface, view.table) * view.dielectricCompensation;
   const float3 metalSpecular = GetMetalSpecularAlbedo(surface, view.table) * view.metalCompensation;
   const float3 specular = prefiltered * lerp(dielectricSpecular, metalSpecular, surface.baseMetalness);

   // Metals have no diffuse reflection, so it is mixed by metalness like the specular lobes
   // (see EvaluateBrdf). Ambient occlusion only darkens environment light: it says how much
   // of the environment a point can see, and says nothing about a punctual light, which
   // shadows will handle.
   return (diffuse * (1.0 - surface.baseMetalness) + specular) * (occlusion * maps.intensity);
}

// ------------------------------------------------------------------------------------
// Tone mapping
// ------------------------------------------------------------------------------------

// Maps exposed scene values, which can be far above 1, into the 0-1 range the display can
// show.
//
// This is Khronos' PBR Neutral tone mapper (https://github.com/KhronosGroup/ToneMapping),
// designed for viewing glTF products: colors below about 0.8 pass through almost
// unchanged, so a material's base color looks like its base color, and only highlights are
// compressed, desaturating towards white as they approach it. Filmic curves such as ACES
// instead shift hues and add contrast across the whole range, which suits games with a
// graded look but misrepresents materials.
float3 ToneMapPbrNeutral(float3 color) {
   const float startCompression = 0.8 - 0.04;
   const float desaturation = 0.15;

   // A small toe: very dark values are lowered a little, to keep blacks black after the
   // offset below.
   const float x = min(color.r, min(color.g, color.b));
   const float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
   color -= offset;

   const float peak = max(color.r, max(color.g, color.b));
   if (peak < startCompression) {
      return color;
   }

   // Compress the brightest channel smoothly towards 1, and scale the others with it, so
   // the hue stays the same.
   const float d = 1.0 - startCompression;
   const float newPeak = 1.0 - d * d / (peak + d - startCompression);
   color *= newPeak / peak;

   // The more a color was compressed, the more it moves towards white, as very bright
   // light does on film and in the eye.
   const float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
   return lerp(color, float3(newPeak), g);
}
