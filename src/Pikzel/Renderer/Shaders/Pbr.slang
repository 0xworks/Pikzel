// Physically based shading: the OpenPBR Surface material model, punctual lights, image-based
// lighting from the environment and emission. Tone mapping is a pass of its own (ToneMap.slang).
//
// This module holds the shading maths and nothing about resource binding, so it can be read
// (and later reused) on its own. Model.slang binds the data and calls into it. See
// docs/Lighting.md for the reasoning behind each piece, and the OpenPBR specification
// (https://academysoftwarefoundation.github.io/OpenPBR/, v1.1.2) for the model itself.
//
// OpenPBR describes a surface as a stack of layers. From the bottom up:
//  - the base: a mix, by metalness, of a metal and a dielectric, where the dielectric is a
//    glossy specular interface over a body that is diffuse, transmissive (glass, water) or a mix
//    of the two. Its specular lobes may be anisotropic, and may carry an iridescent thin film;
//  - the coat, a clear or tinted layer of varnish over the base;
//  - the fuzz, a layer of fibres or dust over everything.
// Each lobe is a function of its own (EvaluateDielectricSpecular, EvaluateMetalSpecular,
// EvaluateDiffuse, EvaluateCoat, EvaluateFuzz), each with its directional albedo beside it, and
// EvaluateReflectance combines them as the specification's layering does. Transmission is not a
// reflection, so it is not among them: EvaluateTransmissionWeight says how much of the light
// arriving from behind the surface it lets through to the eye, and the caller supplies that light
// (see "Transmission"). The coat, fuzz, anisotropy, thin film and transmission are optional: a material says which it uses in a bit mask
// (Surface.features), and the code for each is skipped behind a branch on its bit. The branch
// is the same for every pixel of a draw, so the GPU does not diverge on it.
//
// The specification allows approximations that trade accuracy for speed. The ones made here
// are the standard real-time ones: Schlick's Fresnel, GGX with a split-sum table for
// environment light, and albedo scaling for layering; each is described where it is made.
//
// The lobe functions are pure: each takes directions and parameters already resolved (colors,
// roughnesses, indices of refraction, the normal and tangent frame, and any albedo it needs,
// passed in), and reads no texture, lookup table, environment map or constant buffer. All of
// that happens outside them: in Model.slang, which samples the material's textures into a
// Surface, and in the table lookups and environment lighting at the end of this file, which
// hold the approximations only a rasteriser needs (the split-sum table, the prefiltered
// environment, the bent reflection vector for anisotropy). This is so that the same lobes can
// serve a path tracer, as a reference to check the rasteriser against: it would call them from
// ray tracing shaders, with sampling and pdf functions beside each evaluate function, and the
// albedos computed by its own means. The white furnace test (tests/Renderer/PbrFurnaceTests.cpp)
// already uses them that way, integrating them by Monte Carlo.
//
// Units: light arrives as illuminance E, in lux. A surface lit by E reflects radiance
// L = BRDF * E * cos(theta), in candela per square metre (nits), where theta is the angle
// between the surface normal and the light. Emission is in nits too. Camera exposure
// (applied by the caller) turns radiance into a display value.

static const float PI = 3.14159265358979;

// ------------------------------------------------------------------------------------
// Surface
// ------------------------------------------------------------------------------------

// The optional parts of the model a material uses. Must match MaterialFeature in GpuAssets.h.
static const uint MATERIAL_FEATURE_COAT = 1;
static const uint MATERIAL_FEATURE_FUZZ = 2;
static const uint MATERIAL_FEATURE_ANISOTROPY = 4;
static const uint MATERIAL_FEATURE_THIN_FILM = 8;
static const uint MATERIAL_FEATURE_TRANSMISSION = 32;

// A material, evaluated at one point: OpenPBR's parameters, named as in the specification
// but in camelCase (see MaterialData in ModelData.h for each one's meaning and range).
// Parameters of a layer the material does not use (see features) are not read.
struct Surface {
   // Which of the optional layers the material uses: MATERIAL_FEATURE_* bits.
   uint features;
   // Base.
   float baseWeight;
   float3 baseColor;
   float baseMetalness;
   float baseDiffuseRoughness;
   // Specular.
   float specularWeight;
   float3 specularColor;
   float specularRoughness;
   float specularRoughnessAnisotropy;
   float specularIor;
   // Transmission. The depth is in metres; 0 makes transmissionColor a tint at the surface.
   float transmissionWeight;
   float3 transmissionColor;
   float transmissionDepth;
   // How far refracted light travels inside the object before it leaves, in metres in world
   // space: the material's thickness, scaled as the mesh is. The engine's setting, outside
   // OpenPBR (see "Transmission" below). 0 for a thin-walled surface.
   float transmissionThickness;
   // Thin film. The thickness is in micrometres.
   float thinFilmWeight;
   float thinFilmThickness;
   float thinFilmIor;
   // Coat.
   float coatWeight;
   float3 coatColor;
   float coatRoughness;
   float coatIor;
   float coatDarkening;
   // Fuzz.
   float fuzzWeight;
   float3 fuzzColor;
   float fuzzRoughness;
   // Emission: emission_color times emission_luminance, in nits.
   float3 emission;
   // The surface normal (geometry_normal, after normal mapping), pointing out of the surface.
   // Normalised.
   float3 normal;
   // geometry_tangent, the direction anisotropy stretches the highlight along, and the
   // bitangent across it. Normalised and perpendicular to normal. Anisotropy only.
   float3 tangent;
   float3 bitangent;
   // geometry_coat_normal: the coat's own normal, normalised. Coat only.
   float3 coatNormal;
};

bool HasFeature(Surface surface, uint feature) {
   return (surface.features & feature) != 0;
}

// Roughness squared, the "alpha" the microfacet functions use. Squaring makes the authored
// value perceptually linear: equal steps in roughness look like equal steps in blur. OpenPBR
// defines alpha the same way.
//
// Perfectly smooth surfaces are not allowed. A punctual light is infinitely small, so its
// reflection in a mirror is a single infinitely bright point that aliases and flickers. A
// small minimum roughness spreads it out a little. 0.045 is the value Filament uses, which
// keeps alpha comfortably above zero in 16-bit floats too.
static const float MIN_ROUGHNESS = 0.045;

float RoughnessToAlpha(float roughness) {
   const float clamped = clamp(roughness, MIN_ROUGHNESS, 1.0);
   return clamped * clamped;
}

// The roughness of the base's specular lobes, widened by a rough coat above them.
//
// Light reflected by the base passes through the coat's rough surface on its way in and on its
// way out, and each pass blurs it. OpenPBR's recommended approximation treats each microfacet
// distribution as a Gaussian in slope space, with variance r^4, and the blurring as a
// convolution, which adds variances: the coat's twice, once per pass.
//
//    r'_base = lerp(r_base, min(1, r_base^4 + 2 r_coat^4)^(1/4), coat_weight)
//
// Without a coat this is specular_roughness as it is.
float GetBaseRoughness(Surface surface) {
   const float roughness = surface.specularRoughness;
   if (!HasFeature(surface, MATERIAL_FEATURE_COAT)) {
      return roughness;
   }
   const float base2 = roughness * roughness;
   const float coat2 = surface.coatRoughness * surface.coatRoughness;
   const float roughened = sqrt(sqrt(min(1.0, base2 * base2 + 2.0 * coat2 * coat2)));
   return lerp(roughness, roughened, surface.coatWeight);
}

float GetAlpha(Surface surface) {
   return RoughnessToAlpha(GetBaseRoughness(surface));
}

// ------------------------------------------------------------------------------------
// Microfacet specular reflection
// ------------------------------------------------------------------------------------
//
// Every specular lobe here, the dielectric's, the metal's and the coat's, is a Cook-Torrance
// microfacet model. The surface is treated as a mass of tiny mirror facets, oriented randomly
// about the normal. Only the facets whose normal is the half vector H (halfway between the view
// and light directions) reflect light from the light into the eye:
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

// D * V: the microfacet lobe without its Fresnel term.
float EvaluateMicrofacetLobe(float nDotH, float nDotV, float nDotL, float alpha) {
   return DistributionGgx(nDotH, alpha) * VisibilitySmithGgxCorrelated(nDotV, nDotL, alpha);
}

// Anisotropy
// ----------
//
// Brushed and machined metals have microscopic grooves running one way, so their facets tilt
// more across the grooves than along them, and highlights stretch into streaks. GGX describes
// this with two alphas, alpha_t along the tangent and alpha_b along the bitangent:
//
//    D(h) = 1 / (pi alpha_t alpha_b ((t.h / alpha_t)^2 + (b.h / alpha_b)^2 + (n.h)^2)^2)
//
// which is the isotropic GGX when they are equal. OpenPBR derives them from specular_roughness
// r and specular_roughness_anisotropy a:
//
//    alpha_t = r^2 sqrt(2 / (1 + (1 - a)^2)),    alpha_b = (1 - a) alpha_t
//
// so that alpha_t^2 + alpha_b^2 = 2 r^4 whatever a is: the average roughness is kept, and a
// renderer that ignores anisotropy still shows a highlight of about the right size. That is
// also why the split-sum table, which is isotropic, is looked up at r for an anisotropic lobe:
// it is the lobe's average, and its directional albedo differs little. The white furnace test
// (tests/Renderer/PbrFurnaceTests.cpp) measures how little: for a white metal of roughness 0.5
// and anisotropy 0.8, within 1% from most views, but 2.6% too bright seen at N.V = 0.25 along
// the tangent, where multiple scattering compensation from the isotropic albedo overshoots.
// Looking the table up at other effective roughnesses (the alphas' geometric mean, or the
// alpha along the view) was tried and was worse elsewhere.

// alpha_t and alpha_b. With full anisotropy alpha_b would be 0, a lobe infinitely thin across
// the tangent, so it keeps the same minimum as an isotropic alpha.
float2 GetAnisotropicAlpha(Surface surface) {
   const float roughness = clamp(GetBaseRoughness(surface), MIN_ROUGHNESS, 1.0);
   const float across = 1.0 - surface.specularRoughnessAnisotropy;
   const float alphaT = roughness * roughness * sqrt(2.0 / (1.0 + across * across));
   const float alphaB = max(across * alphaT, MIN_ROUGHNESS * MIN_ROUGHNESS);
   return float2(alphaT, alphaB);
}

// The anisotropic GGX distribution, in the form Filament uses, which avoids dividing by
// each alpha separately.
float DistributionGgxAnisotropic(float nDotH, float tDotH, float bDotH, float2 alpha) {
   const float alpha2 = alpha.x * alpha.y;
   const float3 d = float3(alpha.y * tDotH, alpha.x * bDotH, alpha2 * nDotH);
   const float w2 = alpha2 / dot(d, d);
   return alpha2 * w2 * w2 / PI;
}

// Smith's height-correlated visibility for anisotropic GGX (Heitz 2014), as above: each
// direction's Lambda uses the alpha along its own projection onto the surface.
float VisibilitySmithGgxCorrelatedAnisotropic(float3 nTbV, float3 nTbL, float2 alpha) {
   const float lambdaV = nTbL.x * length(float3(alpha.x * nTbV.y, alpha.y * nTbV.z, nTbV.x));
   const float lambdaL = nTbV.x * length(float3(alpha.x * nTbL.y, alpha.y * nTbL.z, nTbL.x));
   return 0.5 / (lambdaV + lambdaL);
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

// The reflectance at normal incidence of an interface between two media, from the ratio of
// their indices of refraction, eta = (index below) / (index above):
//
//    F0 = ((eta - 1) / (eta + 1))^2
float IorRatioToF0(float eta) {
   const float ratio = (eta - 1.0) / (eta + 1.0);
   return ratio * ratio;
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
// roughness. The coat's lobe is a GGX lobe too, so it is looked up in the same table, with its
// own N.V and roughness.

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
// the metal's from its color, the coat's from its own index. The same factors are applied to
// environment lighting and to punctual lights, so a surface lit by both stays consistent.
// Fdez-Aguera 2019 is an alternative for environment lighting that models the extra bounces
// as diffuse light, but it is a different formula with a different assumption, and would make
// the two kinds of light disagree slightly. Kulla and Conty 2017 is more accurate, but needs
// further tables for little visible gain.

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
// Thin film
// ------------------------------------------------------------------------------------
//
// A transparent film about as thick as a wavelength of light (a soap bubble, oil on water, the
// oxide on heated metal) reflects light from its top and from its bottom, and the two
// reflections interfere: some wavelengths add up and others cancel, depending on the extra
// distance the lower reflection travels, which changes with the film's thickness and with the
// angle. The result is the colored fringes of iridescence.
//
// OpenPBR recommends Belcour and Barla 2017 ("A Practical Extension to Microfacet Theory for
// the Modeling of Varying Iridescence"), which replaces the Fresnel term of the interface the
// film sits on. It sums the light bouncing inside the film as a series (an Airy summation),
// and, rather than evaluating it for many wavelengths, integrates each term against the CIE
// color matching functions analytically, using Gaussian fits of their Fourier transforms. Two
// terms of the series are enough. The film is assumed smooth and thinner than a microfacet, so
// it changes each facet's Fresnel term and nothing else.
//
// This is the Khronos glTF sample renderer's implementation of the paper, as KHR_materials_
// iridescence describes. Its approximations: the interfaces use Schlick's Fresnel rather than
// the full equations, with the phase shift only flipping (0 or pi) at each reflection; the
// substrate's index of refraction is recovered from its f0 as if it were a dielectric in air,
// so a metal's extinction (the imaginary part of its index) is ignored, a simpler choice than
// the specification's suggestion (Gulbrandsen 2014); and colors are computed in XYZ and
// converted to linear Rec.709, which can leave the gamut, so they are clamped at 0.
//
// The film's weight blends between the Fresnel term with and without the film, as OpenPBR's
// coverage weight does.

// Fresnel equations' index of refraction for a reflectance at normal incidence, for an
// interface with air (the inverse of IorRatioToF0).
float3 F0ToIor(float3 f0) {
   const float3 root = sqrt(min(f0, 0.9999));
   return (1.0 + root) / (1.0 - root);
}

// The color, in linear Rec.709, of one interference term of optical path difference opd (in
// nanometres) and phase shift: the sensitivity of the eye's XYZ responses to a cosine of that
// period, from the paper's Gaussian fits.
float3 EvaluateInterferenceSensitivity(float opd, float3 shift) {
   const float phase = 2.0 * PI * opd * 1.0e-9;
   const float3 value = float3(5.4856e-13, 4.4201e-13, 5.2481e-13);
   const float3 position = float3(1.6810e+06, 1.7953e+06, 2.2084e+06);
   const float3 variance = float3(4.3278e+09, 9.3046e+09, 6.6121e+09);

   float3 xyz = value * sqrt(2.0 * PI * variance) * cos(position * phase + shift) * exp(-phase * phase * variance);
   xyz.x += 9.7470e-14 * sqrt(2.0 * PI * 4.5282e+09) * cos(2.2399e+06 * phase + shift.x) * exp(-4.5282e+09 * phase * phase);
   xyz /= 1.0685e-7;

   return float3(
      3.2404542 * xyz.x - 1.5371385 * xyz.y - 0.4985314 * xyz.z,
      -0.9692660 * xyz.x + 1.8760108 * xyz.y + 0.0415560 * xyz.z,
      0.0556434 * xyz.x - 0.2040259 * xyz.y + 1.0572252 * xyz.z);
}

// The Fresnel reflectance of a film of index filmIor and thickness thickness (nanometres) on a
// substrate of normal-incidence reflectance substrateF0, under a medium of index outsideIor,
// for light at cosine cosTheta1 to the facet's normal.
float3 FresnelThinFilm(float outsideIor, float filmIor, float thickness, float cosTheta1, float3 substrateF0) {
   // As the film thins to nothing its index fades to the outside medium's, so that the
   // interference fades out smoothly rather than leaving a film of zero thickness.
   const float ior = lerp(outsideIor, filmIor, smoothstep(0.0, 0.03, thickness));
   // The angle inside the film, by Snell's law. Total internal reflection reflects everything.
   const float sinTheta2Squared = (outsideIor / ior) * (outsideIor / ior) * (1.0 - cosTheta1 * cosTheta1);
   const float cosTheta2Squared = 1.0 - sinTheta2Squared;
   if (cosTheta2Squared < 0.0) {
      return float3(1.0);
   }
   const float cosTheta2 = sqrt(cosTheta2Squared);

   // The top of the film: reflection R12, and the light that gets in and back out, T121.
   // Reflecting off a denser medium shifts the phase by half a wavelength.
   const float r12 = FresnelSchlick(IorRatioToF0(ior / outsideIor), 1.0, cosTheta1);
   const float t121 = 1.0 - r12;
   const float phi21 = ior < outsideIor ? 0.0 : PI;

   // The bottom of the film, against the substrate.
   const float3 substrateIor = F0ToIor(substrateF0);
   const float3 r23 = FresnelSchlick(((substrateIor - ior) / (substrateIor + ior)) * ((substrateIor - ior) / (substrateIor + ior)), float3(1.0), cosTheta2);
   const float3 phi23 = select(substrateIor < ior, float3(PI), float3(0.0));

   // The extra distance the light reflected at the bottom travels, and its total phase shift.
   const float opd = 2.0 * ior * thickness * cosTheta2;
   const float3 phi = phi21 + phi23;

   // The Airy series: the reflections that do not interfere (m = 0), then the interfering
   // pairs of each order m, which shrink geometrically.
   const float3 r123 = clamp(r12 * r23, 1e-5, 0.9999);
   const float3 rs = t121 * t121 * r23 / (1.0 - r123);
   float3 reflectance = r12 + rs;
   float3 cm = rs - t121;
   [unroll]
   for (int m = 1; m <= 2; ++m) {
      cm *= sqrt(r123);
      reflectance += cm * 2.0 * EvaluateInterferenceSensitivity(float(m) * opd, float(m) * phi);
   }
   return max(reflectance, 0.0);
}

// The film sits under the coat where there is one, so the medium above it is a mix of the
// coat and the air, by the coat's weight (the fuzz is index-matched to the air).
float GetThinFilmOutsideIor(Surface surface) {
   return HasFeature(surface, MATERIAL_FEATURE_COAT) ? lerp(1.0, surface.coatIor, surface.coatWeight) : 1.0;
}

// The film's Fresnel term over a substrate of reflectance f0, at cosine mu.
float3 EvaluateThinFilm(Surface surface, float3 f0, float mu) {
   return FresnelThinFilm(GetThinFilmOutsideIor(surface), surface.thinFilmIor, surface.thinFilmThickness * 1000.0, mu, f0);
}

// The albedo of a lobe with a film needs the film's Fresnel term integrated over every facet
// the lobe reflects from, which the split-sum table cannot do, as it is not of Schlick's form.
// So it is approximated by the Schlick curve, rising to 1 at grazing, that passes through the
// film's reflectance towards the eye, filmV, at mu = N.V: this f0. The table then gives that
// curve's albedo. It is exact for a smooth surface, whose facets all see the view at N.V. For
// a rough one it keeps the albedo's rise towards grazing angles, which taking the film's
// reflectance towards the eye as it is would miss, losing several percent of the light there
// (the white furnace test showed 9% at N.V = 0.25).
float3 GetThinFilmEquivalentF0(float3 filmV, float mu) {
   const float grazing = pow(1.0 - mu, 5.0);
   return saturate((filmV - grazing) / max(1.0 - grazing, 1e-4));
}

// ------------------------------------------------------------------------------------
// Dielectric specular
// ------------------------------------------------------------------------------------
//
// The dielectric's specular interface: a microfacet lobe whose Fresnel term follows from the
// index of refraction, specular_ior. Light it does not reflect enters the surface, where the
// diffuse lobe takes over (see EvaluateReflectance).

// The ratio of the indices of refraction across the dielectric's surface.
//
// In air it is specular_ior. Under a coat it is the dielectric's index over the coat's, which
// reflects less: a coat with the same index as the base hides the base's reflection entirely.
// Where a coat is denser than the base, light inside it could be totally internally reflected
// at the base; that cannot happen for light that came in through a smooth coat, so OpenPBR
// recommends inverting the ratio there (following Kutz et al. 2021) rather than showing the
// spurious bright ring it would cause. A partial coat mixes the two:
//
//    eta_s = lerp(n_base / n_air, n_base / n_coat, coat_weight)
float GetBaseIorRatio(Surface surface) {
   if (!HasFeature(surface, MATERIAL_FEATURE_COAT)) {
      return surface.specularIor;
   }
   const float underCoat = surface.coatIor > surface.specularIor ? surface.coatIor / surface.specularIor : surface.specularIor / surface.coatIor;
   return lerp(surface.specularIor, underCoat, surface.coatWeight);
}

// The dielectric's reflectance at normal incidence (looking straight at the surface).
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
   return min(surface.specularWeight * IorRatioToF0(GetBaseIorRatio(surface)), 1.0);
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

// The dielectric's Fresnel term at cosine mu between the light and the facet: Schlick's, or,
// under a thin film, blended towards the film's by its weight. The film's term is scaled by
// F90, so that a specular weight below 1 dims it as it dims Schlick's.
float3 GetDielectricFresnel(Surface surface, float f0, float f90, float mu) {
   const float schlick = FresnelSchlick(f0, f90, mu);
   if (!HasFeature(surface, MATERIAL_FEATURE_THIN_FILM)) {
      return schlick;
   }
   return lerp(float3(schlick), EvaluateThinFilm(surface, f0, mu) * f90, surface.thinFilmWeight);
}

// The dielectric specular lobe, untinted. specular_color tints it where it is used: OpenPBR
// applies the tint to the reflection seen from above only, not to the light that passes
// through the interface into the diffuse body, so the untinted lobe is what layering needs.
// It is an artist's control, not a physical one.
float3 EvaluateDielectricSpecular(Surface surface, float f0, float f90, float vDotH, float microfacetLobe) {
   return GetDielectricFresnel(surface, f0, f90, vDotH) * microfacetLobe;
}

// The dielectric specular lobe's directional albedo towards the eye, untinted. filmF0 is the
// film's equivalent f0 (see GetThinFilmEquivalentF0), unused without a film.
float3 GetDielectricSpecularAlbedo(Surface surface, float f0, float f90, float3 filmF0, SpecularAlbedoTable table) {
   const float schlick = GetSchlickAlbedo(f0, f90, table);
   if (!HasFeature(surface, MATERIAL_FEATURE_THIN_FILM)) {
      return schlick;
   }
   return lerp(float3(schlick), f90 * GetSchlickAlbedo(filmF0, 1.0, table), surface.thinFilmWeight);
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
//
// Under a coat, a metal's reflectance should change too, since it now meets the coat rather
// than air. F82-tint is defined against air and does not say how, so it is left as it is, an
// approximation that makes coated metals slightly brighter than they should be.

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

// The metal specular lobe. specular_weight scales the metal's whole reflection. Under a thin
// film, the Fresnel term blends towards the film's over the metal (see EvaluateThinFilm).
float3 EvaluateMetalSpecular(Surface surface, float vDotH, float microfacetLobe) {
   const float3 f0 = GetMetalF0(surface);
   float3 fresnel = FresnelF82Tint(f0, surface.specularColor, vDotH);
   if (HasFeature(surface, MATERIAL_FEATURE_THIN_FILM)) {
      fresnel = lerp(fresnel, EvaluateThinFilm(surface, f0, vDotH), surface.thinFilmWeight);
   }
   return surface.specularWeight * fresnel * microfacetLobe;
}

// The metal specular lobe's directional albedo towards the eye: Schlick's albedo, minus the
// bump's, whose integral is the table's C. Under a film, as for the dielectric (see
// GetDielectricSpecularAlbedo).
float3 GetMetalSpecularAlbedo(Surface surface, float3 filmF0, SpecularAlbedoTable table) {
   const float3 f0 = GetMetalF0(surface);
   const float3 schlick82 = FresnelSchlick(f0, 1.0, F82_MU);
   const float3 bumpScale = schlick82 * (1.0 - surface.specularColor) / (F82_MU * pow(1.0 - F82_MU, 6.0));
   float3 albedo = max(GetSchlickAlbedo(f0, 1.0, table) - bumpScale * table.c, 0.0);
   if (HasFeature(surface, MATERIAL_FEATURE_THIN_FILM)) {
      albedo = lerp(albedo, GetSchlickAlbedo(filmF0, 1.0, table), surface.thinFilmWeight);
   }
   return surface.specularWeight * albedo;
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
// (see EvaluateReflectance) it is the lobe's rho as it is.
float3 GetDiffuseColor(Surface surface) {
   return surface.baseWeight * surface.baseColor;
}

// The fraction of the dielectric's body that scatters diffusely rather than transmitting:
// 1 - transmission_weight (see "Transmission").
float GetDiffuseFraction(Surface surface) {
   return HasFeature(surface, MATERIAL_FEATURE_TRANSMISSION) ? 1.0 - surface.transmissionWeight : 1.0;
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
// Coat
// ------------------------------------------------------------------------------------
//
// A layer of clear or tinted dielectric over the base, such as varnish, lacquer or car paint's
// clear coat. Its surface is a GGX microfacet lobe of its own, with coat_roughness and an
// index of refraction coat_ior, and its own normal (geometry_coat_normal), so a smooth coat can
// lie over a bumpy base. Light that its surface does not reflect passes through it to the base
// and back, and on the way:
//
//  - it is absorbed. coat_color is the square of the coat's transmittance seen head-on, so
//    light that crosses it twice, in and out, comes out tinted by coat_color. At an angle the
//    path through the coat is longer, so the tint deepens towards grazing: with T the
//    transmittance head-on, light refracted into the coat at cosine mu_t is tinted by
//    T^(1 / mu_t) on each pass. The coat's own reflection is not tinted;
//  - it is darkened. Light the base reflects partly reflects back down off the underside of the
//    coat, and returns to the base to be absorbed again, which darkens and saturates the base,
//    as varnish deepens the color of wood (see GetCoatDarkening);
//  - it is blurred, which the base's roughness accounts for (see GetBaseRoughness), and it
//    meets the coat rather than the air, which lowers the base's reflectance (see
//    GetBaseIorRatio).
//
// Like every layer, the coat combines with what is below by albedo scaling, with coat_weight as
// its coverage (see EvaluateReflectance).

// The coat's reflectance at normal incidence, against the air.
float GetCoatF0(Surface surface) {
   return IorRatioToF0(surface.coatIor);
}

// The coat's specular lobe, f cos for light from l: untinted, compensated for multiple
// scattering like the base's lobes.
float EvaluateCoat(Surface surface, float3 v, float3 l, float coatNDotV, float coatNDotL, float compensation) {
   const float3 h = normalize(v + l);
   const float nDotH = saturate(dot(surface.coatNormal, h));
   const float vDotH = saturate(dot(v, h));
   const float lobe = EvaluateMicrofacetLobe(nDotH, coatNDotV, coatNDotL, RoughnessToAlpha(surface.coatRoughness));
   return FresnelSchlick(GetCoatF0(surface), 1.0, vDotH) * lobe * compensation * coatNDotL;
}

// The coat lobe's directional albedo towards the eye, E_coat, with multiple scattering.
float GetCoatAlbedo(Surface surface, SpecularAlbedoTable coatTable, float compensation) {
   return saturate(GetSchlickAlbedo(GetCoatF0(surface), 1.0, coatTable) * compensation);
}

// The length of a ray's path through the coat, in coat thicknesses: 1 / mu_t, where mu_t is the
// cosine of the ray, at cosine mu to the coat's normal outside it, once refracted into it.
float GetCoatPathLength(Surface surface, float mu) {
   const float sinTheta2 = (1.0 - mu * mu) / (surface.coatIor * surface.coatIor);
   return rsqrt(max(1.0 - sinTheta2, 1e-4));
}

// The coat's transmittance along a path of the given length: T^length, where T, the
// transmittance head-on, is the square root of coat_color.
float3 GetCoatTransmittance(Surface surface, float pathLength) {
   return pow(surface.coatColor, 0.5 * pathLength);
}

// E_F(eta): the Fresnel reflectance of an interface averaged over the hemisphere, by d'Eon's
// fit (d'Eon 2021, "A Hitchhiker's Guide to Multiple Scattering"), accurate to 0.2% for eta
// from 1 to 3. An index below 1 follows from its inverse, by reciprocity.
float GetAverageFresnel(float eta) {
   const float e = max(eta, 1.0 / eta);
   const float average = log((10893.0 * e - 1438.2) / (-774.4 * e * e + 10212.0 * e + 1.0));
   return eta >= 1.0 ? average : 1.0 - eta * eta * (1.0 - average);
}

// The factor that darkens the base under the coat, OpenPBR's recommended approximation.
//
// For a diffuse base of albedo E_b under a smooth coat, light bounces between the two: each
// time the base reflects it, a fraction K reflects back down off the underside of the coat
// instead of escaping, and the base absorbs part of it again. Summing the bounces, the base's
// reflection is scaled by
//
//    Delta = (1 - K) / (1 - E_b K)
//
// which is 1 for a white base (nothing is absorbed, so nothing is lost) and darkens dark
// colors most, saturating them. K depends on how the base reflects: light leaving a rough base
// in every direction is mostly caught by total internal reflection, K_r = 1 - (1 - E_F) / eta^2,
// while light a smooth base reflects leaves at the angle it came in, so K_s is the coat's
// Fresnel term towards the eye. K blends the two by an estimate of the base's roughness,
// r_b: rough for a dielectric's diffuse body, by as much as its specular reflection is weak.
//
// E_b is the base's albedo seen head-on, estimated from its parts. coat_darkening (delta)
// scales the effect, from none at 0 to physical at 1, and coat_weight (C) its coverage:
//
//    lerp(1, Delta, C delta)
float3 GetCoatDarkening(Surface surface, float coatNDotV) {
   const float eta = surface.coatIor;
   const float internalRough = 1.0 - (1.0 - GetAverageFresnel(eta)) / (eta * eta);
   const float internalSmooth = FresnelSchlick(GetCoatF0(surface), 1.0, coatNDotV);
   const float dielectricF0 = GetDielectricF0(surface);
   const float dielectricRoughness = lerp(1.0, surface.specularRoughness, saturate(dielectricF0));
   const float baseRoughness = lerp(dielectricRoughness, surface.specularRoughness, surface.baseMetalness);
   const float k = lerp(internalSmooth, internalRough, baseRoughness);

   // A transmissive body reflects nothing back up: light entering it leaves through the far side.
   const float3 dielectricAlbedo = surface.specularColor * dielectricF0 + (1.0 - dielectricF0) * GetDiffuseFraction(surface) * GetDiffuseColor(surface);
   const float3 metalAlbedo = surface.specularWeight * GetMetalF0(surface);
   const float3 baseAlbedo = saturate(lerp(dielectricAlbedo, metalAlbedo, surface.baseMetalness));
   const float3 darkening = (1.0 - k) / max(1.0 - baseAlbedo * k, 1e-4);
   return lerp(float3(1.0), darkening, surface.coatWeight * surface.coatDarkening);
}

// ------------------------------------------------------------------------------------
// Fuzz
// ------------------------------------------------------------------------------------
//
// A layer of fibres or dust on top of everything: velvet, felt, peach skin, a dusty shelf.
// OpenPBR models it as a thin volume of fibre-like microflakes standing up from the surface,
// purely scattering (it absorbs nothing, and lets through, untinted, all the light it does not
// reflect), and recommends the model of Zeltner, Burley and Chiang 2022 ("Practical
// Multiple-Scattering Sheen Using Linearly Transformed Cosines"). They simulated light
// scattering in such a volume and fitted the result with:
//
//  - E_fuzz(mu_o, roughness), the volume's albedo towards the eye, and
//  - D(l), a lobe shaped like the reflection, as a linearly transformed cosine (LTC; Heitz et
//    al. 2016): a clamped cosine lobe, distorted by a 3x3 matrix into the shape needed, which
//    stays normalised (it integrates to 1 over the hemisphere) whatever the matrix.
//
//    f_fuzz cos = fuzz_color E_fuzz(mu_o) D(l)
//
// so the fuzz's albedo is exactly fuzz_color E_fuzz, which is what albedo scaling needs. The
// paper tabulates the fit; the functions below are the paper authors' own rational fits to the
// tables, as MaterialX implements them, which need no texture. fuzz_roughness runs from fibres
// standing straight up (a strong sheen at grazing angles) to round dust (a broad, soft lobe).
//
// The fuzz settles on whatever is below it, so its normal follows the coat's where there is a
// coat and the base's where there is not; OpenPBR allows blending the two by coat_weight.
//
// The plan for this engine was a precomputed table of E_fuzz generated alongside the split-sum
// table. With the fits in closed form there is nothing to generate: E_fuzz is cheaper to
// evaluate than to look up, and exact to the fit.

// The fits are valid for roughness from 0.01 to 1.
float ClampFuzzRoughness(float roughness) {
   return clamp(roughness, 0.01, 1.0);
}

// E_fuzz: a Gaussian in mu with an offset, each a rational function of roughness.
float GetFuzzAlbedo(float mu, float roughness) {
   const float r = roughness;
   const float s = r * (0.0206607 + 1.58491 * r) / (0.0379424 + r * (1.32227 + r));
   const float m = r * (-0.193854 + r * (-1.14885 + r * (1.7932 - 0.95943 * r * r))) / (0.046391 + r);
   const float o = r * (0.000654023 + (-0.0207818 + 0.119681 * r) * r) / (1.26264 + r * (-1.92021 + r));
   const float x = (mu - m) / s;
   return exp(-0.5 * x * x) / (s * sqrt(2.0 * PI)) + o;
}

// The inverse LTC matrix, [[a, 0, b], [0, a, 0], [0, 0, 1]] in a frame with x towards the eye
// in the surface plane, by its two coefficients' fits.
float2 GetFuzzLtcInverse(float mu, float roughness) {
   const float x = mu;
   const float y = roughness;
   const float a = (2.58126 * x + 0.813703 * y) * y / (1.0 + 0.310327 * x * x + 2.60994 * x * y);
   const float b = sqrt(1.0 - x) * (y - 1.0) * y * y * y / (0.0000254053 + 1.71228 * x - 1.71506 * x * y + 1.34174 * y * y);
   return float2(a, b);
}

// D(l), the LTC lobe, for l in the lobe's frame (x towards the eye, z the normal). The inverse
// matrix takes l back to the clamped cosine; the distortion's Jacobian scales the density:
//
//    D(l) = D_cos(M^-1 l / |M^-1 l|) |M^-1| / |M^-1 l|^3 = D_cos(w) a^2 / |w|^4,  w = M^-1 l
//
// with D_cos(w) = max(w.z, 0) / pi for unnormalised w as well. Light below the surface
// returns before the division, which would otherwise be 0 / 0 for l in the surface plane.
float EvaluateFuzzLobe(float3 lobeL, float2 ltcInverse) {
   if (lobeL.z <= 0.0) {
      return 0.0;
   }
   const float a = ltcInverse.x;
   const float3 w = float3(a * lobeL.x + ltcInverse.y * lobeL.z, a * lobeL.y, lobeL.z);
   const float lengthSquared = dot(w, w);
   return max(w.z, 0.0) / PI * (a / lengthSquared) * (a / lengthSquared);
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
// The whole stack, in the specification's order, from the bottom:
//
//    f_dielectric = f_dielectric_specular * specular_color + (1 - E_dielectric(v)) * (1 - T) * f_diffuse
//    f_base       = lerp(f_dielectric, f_metal_specular, base_metalness)
//    f_coated     = C f_coat + lerp(1, T_coat^2 (1 - E_coat(v)), C) * darkening * f_base
//    f_surface    = F f_fuzz + (1 - F E_fuzz(v)) * f_coated
//
// with T = transmission_weight (the rest of the body transmits; see "Transmission"),
// C = coat_weight, F = fuzz_weight, T_coat^2 the coat's absorption on the way in and out,
// and darkening as GetCoatDarkening gives it. Each weight is a coverage: a coat of weight 0.5
// covers half of the surface, so its lobe is halved and half of the base is left uncovered.
// The fuzz's albedo scaling is untinted: its color tints its own reflection, but it lets light
// through to the layers below untinted, as the specification asks.
//
// The thin film is not a layer of its own: it changes the base's Fresnel terms. Anisotropy
// changes the shape of the base's lobes.
//
// Everything about the view that this needs, which does not depend on the light, is
// computed once per pixel, in SurfaceView, and shared by every light and the environment.

struct SurfaceView {
   // Towards the eye, normalised.
   float3 v;
   float nDotV;
   SpecularAlbedoTable table;
   float dielectricF0;
   float dielectricF90;
   // Each specular lobe's multiple scattering compensation (see
   // GetSpecularEnergyCompensation).
   float3 dielectricCompensation;
   float3 metalCompensation;
   // E_dielectric(v): the dielectric specular lobe's albedo towards the eye, untinted and with
   // multiple scattering, which the diffuse lobe does not receive.
   float3 dielectricAlbedo;
   // E_metal(v), with multiple scattering.
   float3 metalAlbedo;
   // E_F(N.V) for the diffuse lobe (see GetEonSingleScatteringAlbedo).
   float diffuseSingleScatteringAlbedo;

   // Anisotropy: alpha_t and alpha_b, and v in the tangent frame (N.V, T.V, B.V).
   float2 anisotropicAlpha;
   float3 nTbV;

   // Coat: N.V for the coat's normal, its lobe's compensation and albedo E_coat(v), the path
   // length of the view ray through it, and the darkening of the base.
   float coatNDotV;
   float coatCompensation;
   float coatAlbedo;
   float coatPathLengthV;
   float3 coatDarkening;

   // Fuzz: its normal, its albedo E_fuzz(v) (untinted), its lobe's frame (x towards the eye
   // in the surface plane) and inverse LTC matrix.
   float3 fuzzNormal;
   float fuzzAlbedo;
   float3 fuzzX;
   float3 fuzzY;
   float2 fuzzLtcInverse;
};

// table is the split-sum table looked up for the base's lobes, and coatTable for the coat's,
// unused without a coat (see LookUpSpecularAlbedo).
SurfaceView PrepareSurfaceView(Surface surface, float3 v, SpecularAlbedoTable table, SpecularAlbedoTable coatTable) {
   SurfaceView view = (SurfaceView)0;
   view.v = v;
   // Clamping N.V away from zero avoids a division by zero in the visibility term where
   // interpolated normals face slightly away from the eye, at silhouettes.
   view.nDotV = max(dot(surface.normal, v), 1e-4);
   view.table = table;
   view.dielectricF0 = GetDielectricF0(surface);
   view.dielectricF90 = GetDielectricF90(surface);
   view.diffuseSingleScatteringAlbedo = GetEonSingleScatteringAlbedo(view.nDotV, surface.baseDiffuseRoughness);

   // The compensation uses each lobe's f0 as its average reflectance; under a film, the film's
   // equivalent f0 stands in for it.
   float3 dielectricFilmF0 = 0.0;
   float3 metalFilmF0 = 0.0;
   float3 dielectricAverage = view.dielectricF0;
   float3 metalAverage = GetMetalF0(surface);
   if (HasFeature(surface, MATERIAL_FEATURE_THIN_FILM)) {
      dielectricFilmF0 = GetThinFilmEquivalentF0(EvaluateThinFilm(surface, view.dielectricF0, view.nDotV), view.nDotV);
      metalFilmF0 = GetThinFilmEquivalentF0(EvaluateThinFilm(surface, GetMetalF0(surface), view.nDotV), view.nDotV);
      dielectricAverage = lerp(dielectricAverage, dielectricFilmF0 * view.dielectricF90, surface.thinFilmWeight);
      metalAverage = lerp(metalAverage, metalFilmF0, surface.thinFilmWeight);
   }
   view.dielectricCompensation = GetSpecularEnergyCompensation(dielectricAverage, table);
   view.metalCompensation = GetSpecularEnergyCompensation(metalAverage, table);
   view.dielectricAlbedo = GetDielectricSpecularAlbedo(surface, view.dielectricF0, view.dielectricF90, dielectricFilmF0, table) * view.dielectricCompensation;
   view.metalAlbedo = GetMetalSpecularAlbedo(surface, metalFilmF0, table) * view.metalCompensation;

   if (HasFeature(surface, MATERIAL_FEATURE_ANISOTROPY)) {
      view.anisotropicAlpha = GetAnisotropicAlpha(surface);
      view.nTbV = float3(view.nDotV, dot(surface.tangent, v), dot(surface.bitangent, v));
   }

   if (HasFeature(surface, MATERIAL_FEATURE_COAT)) {
      view.coatNDotV = max(dot(surface.coatNormal, v), 1e-4);
      view.coatCompensation = GetSpecularEnergyCompensation(GetCoatF0(surface), coatTable);
      view.coatAlbedo = GetCoatAlbedo(surface, coatTable, view.coatCompensation);
      view.coatPathLengthV = GetCoatPathLength(surface, view.coatNDotV);
      view.coatDarkening = GetCoatDarkening(surface, view.coatNDotV);
   }

   if (HasFeature(surface, MATERIAL_FEATURE_FUZZ)) {
      view.fuzzNormal = surface.normal;
      if (HasFeature(surface, MATERIAL_FEATURE_COAT)) {
         view.fuzzNormal = normalize(lerp(surface.normal, surface.coatNormal, surface.coatWeight));
      }
      const float fuzzNDotV = clamp(dot(view.fuzzNormal, v), 1e-4, 1.0);
      const float roughness = ClampFuzzRoughness(surface.fuzzRoughness);
      view.fuzzAlbedo = saturate(GetFuzzAlbedo(fuzzNDotV, roughness));
      view.fuzzLtcInverse = GetFuzzLtcInverse(fuzzNDotV, roughness);
      // x is v projected onto the surface; looking straight down, any direction will do. The
      // projection uses the unclamped N.V: a normal-mapped normal can face away from the eye,
      // and projecting with the clamped value would leave x tilted out of the surface plane.
      // The frame would then not be orthonormal, light directions could land near w = 0 in
      // EvaluateFuzzLobe, and the lobe would blow up to infinity.
      const float3 x = v - view.fuzzNormal * dot(view.fuzzNormal, v);
      const float lengthSquared = dot(x, x);
      view.fuzzX = lengthSquared > 1e-8 ? x * rsqrt(lengthSquared) : normalize(cross(view.fuzzNormal, abs(view.fuzzNormal.x) < 0.9 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0)));
      view.fuzzY = cross(view.fuzzNormal, view.fuzzX);
   }
   return view;
}

// The base: the dielectric and the metal, mixed by metalness. Returns f cos for light from l.
float3 EvaluateBase(Surface surface, SurfaceView view, float3 l) {
   const float3 n = surface.normal;
   const float nDotL = saturate(dot(n, l));
   if (nDotL <= 0.0) {
      return 0.0;
   }
   const float3 h = normalize(view.v + l);
   const float nDotH = saturate(dot(n, h));
   const float vDotH = saturate(dot(view.v, h));
   float microfacetLobe;
   if (HasFeature(surface, MATERIAL_FEATURE_ANISOTROPY)) {
      const float3 nTbL = float3(nDotL, dot(surface.tangent, l), dot(surface.bitangent, l));
      const float distribution = DistributionGgxAnisotropic(nDotH, dot(surface.tangent, h), dot(surface.bitangent, h), view.anisotropicAlpha);
      microfacetLobe = distribution * VisibilitySmithGgxCorrelatedAnisotropic(view.nTbV, nTbL, view.anisotropicAlpha);
   } else {
      microfacetLobe = EvaluateMicrofacetLobe(nDotH, view.nDotV, nDotL, GetAlpha(surface));
   }

   const float3 dielectricSpecular = surface.specularColor * EvaluateDielectricSpecular(surface, view.dielectricF0, view.dielectricF90, vDotH, microfacetLobe) * view.dielectricCompensation;
   const float3 diffuse = EvaluateDiffuse(surface, nDotL, view.nDotV, dot(l, view.v), view.diffuseSingleScatteringAlbedo);
   const float3 dielectric = dielectricSpecular + (1.0 - saturate(view.dielectricAlbedo)) * GetDiffuseFraction(surface) * diffuse;

   const float3 metal = EvaluateMetalSpecular(surface, vDotH, microfacetLobe) * view.metalCompensation;

   return lerp(dielectric, metal, surface.baseMetalness) * nDotL;
}

// The full surface for light arriving from direction l (towards the light) and leaving towards
// the eye: f cos, the radiance reflected per unit of illuminance from l, with each lobe's
// cosine taken against its own layer's normal. OpenPBR's layers, combined as described above.
float3 EvaluateReflectance(Surface surface, SurfaceView view, float3 l) {
   float3 reflectance = EvaluateBase(surface, view, l);

   if (HasFeature(surface, MATERIAL_FEATURE_COAT)) {
      const float coatNDotL = saturate(dot(surface.coatNormal, l));
      const float coat = coatNDotL > 0.0 ? EvaluateCoat(surface, view.v, l, view.coatNDotV, coatNDotL, view.coatCompensation) : 0.0;
      const float3 absorption = GetCoatTransmittance(surface, view.coatPathLengthV + GetCoatPathLength(surface, coatNDotL));
      const float3 transmission = lerp(float3(1.0), absorption * (1.0 - view.coatAlbedo), surface.coatWeight);
      reflectance = surface.coatWeight * coat + transmission * view.coatDarkening * reflectance;
   }

   if (HasFeature(surface, MATERIAL_FEATURE_FUZZ)) {
      const float3 lobeL = float3(dot(l, view.fuzzX), dot(l, view.fuzzY), dot(l, view.fuzzNormal));
      const float3 fuzz = surface.fuzzColor * view.fuzzAlbedo * EvaluateFuzzLobe(lobeL, view.fuzzLtcInverse);
      reflectance = surface.fuzzWeight * fuzz + (1.0 - surface.fuzzWeight * view.fuzzAlbedo) * reflectance;
   }
   return reflectance;
}

// ------------------------------------------------------------------------------------
// Transmission
// ------------------------------------------------------------------------------------
//
// Glass, water, gems: a dielectric whose body lets light through rather than scattering it
// diffusely. OpenPBR makes transmission a choice for the dielectric's body, beside the diffuse
// slab, mixed by transmission_weight T:
//
//    f_dielectric = specular_color f_dielectric_specular + (1 - E_dielectric(v)) lerp(f_diffuse, f_transmission, T)
//
// The interface is unchanged: light it reflects is never transmitted, as it never reaches the
// diffuse body either. The transmitted lobe has the interface's roughness and index of
// refraction, so rough glass is a blurred, refracted view of what is behind it.
//
// A rasteriser cannot follow the refracted light through the scene. What it can do is look up
// the light arriving from behind the surface in a copy of the opaque scene (see "Scene colour" in
// docs/SceneRenderer.md), where the refracted ray is assumed to leave the object, at a level of
// the copy's blur chain chosen by the lobe's roughness. That lookup is a raster-only
// approximation, so it is the caller's (Model.slang). What stays here, pure like the lobes, is:
//
//  - the direction light is refracted in, by Snell's law (GetTransmissionDirection);
//  - how much of the light arriving from behind reaches the eye (EvaluateTransmissionWeight):
//    the transmissive fraction of the dielectric, less what its interface reflects, less what
//    the coat and fuzz above it reflect or absorb. A white, non-absorbing glass under uniform
//    white light reflects some of it and transmits the rest: the white furnace test checks that
//    the two add up to 1;
//  - the medium's absorption over the distance travelled (EvaluateTransmissionAbsorption).
//
// Punctual lights seen through the surface are left out: the BTDF's response to each light (a
// highlight on the far side of a rough pane) would be a lobe of its own. A light is seen through
// the glass only if it is in the copy, as the sky and emissive surfaces are.

// The direction light from the eye travels in once refracted into the surface, from air into a
// medium of index specular_ior. A coat on top does not change it: refraction through a parallel
// layer leaves the final direction depending only on the outermost and innermost indices.
// Entering a denser medium never reflects totally; for an index below 1 it can, and the ray then
// carries on unbent.
float3 GetTransmissionDirection(Surface surface, float3 v) {
   const float3 t = refract(-v, surface.normal, 1.0 / surface.specularIor);
   return dot(t, t) > 0.0 ? t : -v;
}

// The fraction of the light arriving from behind the surface, along the refracted ray, that
// leaves towards the eye, before the medium's absorption. Weighted like the diffuse lobe it
// replaces: by T, by (1 - base_metalness), and by 1 - E_dielectric(v), the light the interface
// does not reflect; then through the coat, which absorbs it once on its way out and reflects
// E_coat of it back, and the fuzz, as for the rest of the base (see EvaluateReflectance).
//
// Under a coat, the interface's reflection is darkened: part of it reflects back down off the
// coat's underside (see GetCoatDarkening). Over a diffuse body that light is absorbed; a
// transmissive body sends it on through instead. So the transmissive part takes all the light its
// interface does not return to the eye, 1 - E_dielectric(v) * darkening, which keeps reflection
// and transmission adding up to 1 (the white furnace test showed 7% lost at grazing angles
// otherwise).
float3 EvaluateTransmissionWeight(Surface surface, SurfaceView view) {
   if (!HasFeature(surface, MATERIAL_FEATURE_TRANSMISSION)) {
      return 0.0;
   }
   const bool isCoated = HasFeature(surface, MATERIAL_FEATURE_COAT);
   const float3 returned = saturate(view.dielectricAlbedo) * (isCoated ? view.coatDarkening : 1.0);
   float3 weight = surface.transmissionWeight * (1.0 - surface.baseMetalness) * (1.0 - returned);
   if (isCoated) {
      weight *= lerp(float3(1.0), GetCoatTransmittance(surface, view.coatPathLengthV) * (1.0 - view.coatAlbedo), surface.coatWeight);
   }
   if (HasFeature(surface, MATERIAL_FEATURE_FUZZ)) {
      weight *= 1.0 - surface.fuzzWeight * view.fuzzAlbedo;
   }
   return weight;
}

// The fraction of light the medium lets through after a distance (in metres), by the
// Beer-Lambert law: light travelling a distance d through a medium of extinction coefficient sigma
// keeps exp(-sigma d) of itself, per channel. OpenPBR sets sigma through the color white light has
// at depth D = transmission_depth, exp(-sigma D) = transmission_color, so
//
//    sigma = -ln(transmission_color) / D,    T(d) = exp(-sigma d) = transmission_color^(d / D)
//
// which is 1 at d = 0 and transmission_color at d = D: a thin sliver of tinted glass is nearly
// clear, a thick block deeply colored. With D = 0 there is no medium, and the color is a plain
// tint applied at the surface, as for a thin-walled surface, which light crosses without
// travelling inside. A channel of 0 is kept slightly above it, so that the logarithm stays finite.
float3 EvaluateTransmissionAbsorption(float3 color, float depth, float distance) {
   if (depth <= 0.0) {
      return color;
   }
   return pow(max(color, 1e-4), distance / depth);
}


// ------------------------------------------------------------------------------------
// Emission
// ------------------------------------------------------------------------------------

// The light the surface emits, in nits, which is exposed with the light it reflects.
// OpenPBR places emission under the coat, so the coat's absorption tints it on its one pass
// out: lerp(1, T_coat, C). The fuzz absorbs nothing, so it leaves emission as it is.
float3 EvaluateEmission(Surface surface, SurfaceView view) {
   if (!HasFeature(surface, MATERIAL_FEATURE_COAT)) {
      return surface.emission;
   }
   return surface.emission * lerp(float3(1.0), GetCoatTransmittance(surface, view.coatPathLengthV), surface.coatWeight);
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
   // How dark that shadow is, from 0 to 1, less than 1 while it fades in or out.
   float shadowWeight;
   float padding;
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

// The radiance a surface reflects towards the eye from one light. The cosine factor in the
// reflectance, N.L, is how much the light spreads out over a surface it hits at an angle
// (Lambert's cosine law).
float3 ShadeLight(Surface surface, SurfaceView view, float3 position, Light light) {
   const LightSample sample = SampleLight(light, position);
   return EvaluateReflectance(surface, view, sample.directionToLight) * sample.illuminance;
}

// ------------------------------------------------------------------------------------
// Image-based lighting
// ------------------------------------------------------------------------------------
//
// Light from the environment: every direction around the surface, not just the punctual
// lights. Integrating it per pixel would be far too slow, so most of the work is done once,
// when the environment is loaded (see Ibl.slang), leaving a few lookups here.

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

// The split-sum table for a GGX lobe of the given roughness seen at cosine nDotV. Looked up
// once per pixel for the base's lobes and once for the coat's: environment lighting, layering
// and multiple scattering all use it (see SurfaceView).
SpecularAlbedoTable LookUpSpecularAlbedo(float nDotV, float roughness, EnvironmentMaps maps) {
   const float3 abc = maps.brdfLookupTable.SampleLevel(maps.linearSampler, float2(max(nDotV, 1e-4), roughness), 0.0).rgb;
   SpecularAlbedoTable table;
   table.a = abc.x;
   table.b = abc.y;
   table.c = abc.z;
   return table;
}

// The base's table for this surface seen from v.
SpecularAlbedoTable LookUpBaseAlbedo(Surface surface, float3 v, EnvironmentMaps maps) {
   return LookUpSpecularAlbedo(dot(surface.normal, v), GetBaseRoughness(surface), maps);
}

// The coat's table, or an empty one for a surface without a coat.
SpecularAlbedoTable LookUpCoatAlbedo(Surface surface, float3 v, EnvironmentMaps maps) {
   if (!HasFeature(surface, MATERIAL_FEATURE_COAT)) {
      return (SpecularAlbedoTable)0;
   }
   return LookUpSpecularAlbedo(dot(surface.coatNormal, v), surface.coatRoughness, maps);
}

// The environment prefiltered for a lobe of the given roughness around reflection direction r
// (in world space).
float3 SamplePrefiltered(EnvironmentMaps maps, float3 r, float roughness) {
   const float level = roughness * float(maps.specularMipCount - 1);
   return maps.specular.SampleLevel(maps.linearSampler, mul(r, maps.worldToEnvironment).xyz, level).rgb;
}

// Irradiance / pi around normal n (in world space).
float3 SampleIrradiance(EnvironmentMaps maps, float3 n) {
   return maps.irradiance.SampleLevel(maps.linearSampler, mul(n, maps.worldToEnvironment).xyz, 0.0).rgb;
}

// The direction an anisotropic lobe is looked up in. The prefiltered environment is
// isotropic, so it cannot show a stretched reflection; instead, the normal is bent towards
// the direction across the grooves, so that the reflection vector swings along the stretch
// as the view moves, which reads as the streak a brushed surface shows. This is the usual
// approximation (McAuley's, as in Filament and Unreal), scaled down for smooth surfaces,
// where the stretch is too small to see and bending would only distort the reflection.
float3 GetAnisotropicReflection(Surface surface, float3 v) {
   const float3 anisotropicTangent = cross(surface.bitangent, v);
   const float3 anisotropicNormal = cross(anisotropicTangent, surface.bitangent);
   const float bend = surface.specularRoughnessAnisotropy * saturate(5.0 * GetBaseRoughness(surface));
   const float3 bentNormal = normalize(lerp(surface.normal, anisotropicNormal, bend));
   return reflect(-v, bentNormal);
}

// Ambient occlusion, A, is the fraction of the environment a point sees, weighted as diffuse
// light weights it, if the surfaces that hide the rest are black. They are not: light bounces
// off them onto the point, so a bright surface in a crease is darkened less than A says. The
// GTAO paper (Jimenez et al. 2016) fits the result of many bounces, worked out by path tracing,
// with a cubic in A whose coefficients depend on the albedo, here taken to be the surface's own
// (a crease is mostly made of one material). It never darkens more than A itself.
float3 GetMultiBounceOcclusion(float ambientOcclusion, float3 albedo) {
   const float3 a = 2.0404 * albedo - 0.3324;
   const float3 b = -4.7951 * albedo + 0.6417;
   const float3 c = 2.7552 * albedo + 0.6903;
   const float x = ambientOcclusion;
   return max(float3(x), ((x * a + b) * x + c) * x);
}

// How much of the environment's reflection ambient occlusion hides. Occlusion is measured over
// the whole hemisphere, but a reflection gathers light from a lobe around the mirror direction:
// narrow for a smooth surface, which then mostly sees past the occluders when it faces the eye,
// and as wide as the diffuse lobe for a rough one. This is Lagarde and de Rousiers' fit
// ("Moving Frostbite to Physically Based Rendering", 2014), from the ambient occlusion, n.v and
// roughness alone: rough surfaces get about the ambient occlusion, and smooth ones facing the eye
// almost none of it. A better estimate needs the direction of the visible cone (bent normals),
// which GTAO could provide later.
float GetSpecularOcclusion(float ambientOcclusion, float nDotV, float roughness) {
   return saturate(pow(nDotV + ambientOcclusion, exp2(-16.0 * roughness - 1.0)) - 1.0 + ambientOcclusion);
}

// The environment's light reflected towards the eye, through the same layers as
// EvaluateReflectance, with each lobe's response to the environment in place of its BRDF.
//
// Ambient occlusion darkens the diffuse lobes (base and fuzz) by diffuseOcclusion, and the
// reflections (base and coat) by specularOcclusion (see GetMultiBounceOcclusion and
// GetSpecularOcclusion).
float3 ShadeEnvironment(Surface surface, SurfaceView view, EnvironmentMaps maps, float3 diffuseOcclusion, float specularOcclusion) {
   const float3 n = surface.normal;

   // Diffuse: the irradiance arriving around the normal, times the diffuse lobe's albedo
   // towards the eye, less what the specular interface reflects before light gets in. For
   // Lambertian diffuse this is exact. For EON it is exact in a uniform environment, where by
   // reciprocity the light a surface reflects towards the eye is its directional albedo times
   // the incoming radiance, and an approximation otherwise: it keeps EON's flatter look towards
   // the silhouette, but not its back-scattering towards a bright part of the environment.
   const float3 irradiance = SampleIrradiance(maps, n) * diffuseOcclusion;
   const float3 diffuse = (1.0 - saturate(view.dielectricAlbedo)) * GetDiffuseFraction(surface) * GetDiffuseAlbedo(surface, view.diffuseSingleScatteringAlbedo) * irradiance;

   // Specular, by the split-sum approximation: the environment seen in the mirror direction
   // through a lobe of this roughness, times the lobe's directional albedo, as the table gives
   // it for the lobe's Fresnel term. Roughness picks the prefiltered level; levels in between
   // are interpolated, since the sampler filters between mip levels too.
   const float3 r = HasFeature(surface, MATERIAL_FEATURE_ANISOTROPY) ? GetAnisotropicReflection(surface, view.v) : reflect(-view.v, n);
   const float3 prefiltered = SamplePrefiltered(maps, r, GetBaseRoughness(surface)) * specularOcclusion;
   const float3 specular = prefiltered * lerp(surface.specularColor * view.dielectricAlbedo, view.metalAlbedo, surface.baseMetalness);

   // Metals have no diffuse reflection, so it is mixed by metalness like the specular lobes
   // (see EvaluateBase).
   float3 radiance = diffuse * (1.0 - surface.baseMetalness) + specular;

   // The coat: its own reflection, by the split sum for its lobe, over the base, absorbed and
   // darkened. The light reaching the base arrives from every direction; its path through the
   // coat is taken to be the view's, as it is exactly for the base's mirror reflection.
   if (HasFeature(surface, MATERIAL_FEATURE_COAT)) {
      const float3 coatPrefiltered = SamplePrefiltered(maps, reflect(-view.v, surface.coatNormal), surface.coatRoughness) * specularOcclusion;
      const float3 absorption = GetCoatTransmittance(surface, 2.0 * view.coatPathLengthV);
      const float3 transmission = lerp(float3(1.0), absorption * (1.0 - view.coatAlbedo), surface.coatWeight);
      radiance = surface.coatWeight * view.coatAlbedo * coatPrefiltered + transmission * view.coatDarkening * radiance;
   }

   // The fuzz: its albedo times the irradiance around its normal. Its lobe is broad, so the
   // irradiance, which weights the environment by the cosine lobe, stands in for the lobe's
   // own shape. That loses the brighter rim of a low-roughness sheen against a bright sky
   // behind the surface, but keeps the energy right.
   if (HasFeature(surface, MATERIAL_FEATURE_FUZZ)) {
      const float3 fuzzIrradiance = SampleIrradiance(maps, view.fuzzNormal) * diffuseOcclusion;
      radiance = surface.fuzzWeight * surface.fuzzColor * view.fuzzAlbedo * fuzzIrradiance + (1.0 - surface.fuzzWeight * view.fuzzAlbedo) * radiance;
   }

   // Ambient occlusion only darkens environment light, above: it says how much of the
   // environment a point can see, and nothing about a punctual light, which shadows handle.
   return radiance * maps.intensity;
}
