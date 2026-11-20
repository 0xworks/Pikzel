// Physically based shading: the glTF metallic-roughness BRDF, punctual lights, image-based
// lighting from the environment, and tone mapping.
//
// This module holds the shading maths and nothing about resource binding, so it can be read
// (and later reused) on its own. Model.slang binds the data and calls into it. See
// docs/Lighting.md for the reasoning behind each piece.
//
// Units: light arrives as illuminance E, in lux. A surface lit by E reflects radiance
// L = BRDF * E * cos(theta), in candela per square metre, where theta is the angle between
// the surface normal and the light. Camera exposure (applied by the caller) turns that
// radiance into a display value.

static const float PI = 3.14159265358979;

// ------------------------------------------------------------------------------------
// Surface
// ------------------------------------------------------------------------------------

// A material, evaluated at one point.
struct Surface {
   // Linear base color: albedo for dielectrics, specular color for metals.
   float3 baseColor;
   // 0 for dielectrics (plastic, wood, stone), 1 for metals. Values in between are only
   // meant for blending at the edges between the two, such as rust on iron.
   float metallic;
   // Perceptual roughness, as artists author it: 0 is a mirror, 1 fully rough.
   float roughness;
   // The surface normal, pointing out of the surface. Normalised.
   float3 normal;
   // KHR_materials_specular, for the dielectric part only. The weight scales its whole
   // specular reflection, at every angle; the color tints its reflectance head-on (see
   // GetDielectricF0). 1 and white for glTF's standard dielectric.
   float specularWeight;
   float3 specularColor;
};

// Reflectance at normal incidence (looking straight at the surface) of a dielectric, before
// its specular weight. Nearly every dielectric reflects about 4% of light head-on: this is
// the reflectance of a material with an index of refraction of 1.5, ((1.5 - 1) / (1.5 + 1))^2,
// which glTF takes for all of them. KHR_materials_specular lets an artist tint and scale it,
// for surfaces whose highlights a single index of refraction does not describe (cloth, skin
// with painted oiliness, materials converted from older specular workflows). It cannot rise
// above 1, which would reflect more light than arrives.
static const float DIELECTRIC_F0 = 0.04;

float3 GetDielectricF0(Surface surface) {
   return min(DIELECTRIC_F0 * surface.specularColor, 1.0);
}

// Reflectance at normal incidence, dielectric and metal blended by metalness. Metals
// reflect much more than dielectrics, tinted by their color, and have no diffuse reflection
// at all: light that enters a metal is absorbed.
float3 GetF0(Surface surface) {
   return lerp(GetDielectricF0(surface) * surface.specularWeight, surface.baseColor, surface.metallic);
}

// Reflectance at grazing angles, where every surface becomes a mirror (see FresnelSchlick).
// The specular weight scales a dielectric's reflection at every angle, so this too; metals
// keep 1.
float GetF90(Surface surface) {
   return lerp(surface.specularWeight, 1.0, surface.metallic);
}

// The largest of a color's channels.
float MaxComponent(float3 v) {
   return max(v.x, max(v.y, v.z));
}

// The color of diffuse (Lambertian) reflection: the base color for dielectrics, black for
// metals.
float3 GetDiffuseColor(Surface surface) {
   return surface.baseColor * (1.0 - surface.metallic);
}

// Roughness squared, the "alpha" the microfacet functions use. Squaring makes the authored
// value perceptually linear: equal steps in roughness look like equal steps in blur.
//
// Perfectly smooth surfaces are not allowed. A punctual light is infinitely small, so its
// reflection in a mirror is a single infinitely bright point that aliases and flickers. A
// small minimum roughness spreads it out a little. 0.045 is the value Filament uses, which
// keeps alpha comfortably above zero in 16-bit floats too.
float GetAlpha(Surface surface) {
   const float roughness = clamp(surface.roughness, 0.045, 1.0);
   return roughness * roughness;
}

// ------------------------------------------------------------------------------------
// BRDF
// ------------------------------------------------------------------------------------
//
// The specular part is a Cook-Torrance microfacet model. The surface is treated as a mass
// of tiny mirror facets, oriented randomly about the normal. Only the facets whose normal
// is the half vector H (halfway between the view and light directions) reflect light from
// the light into the eye:
//
//    f_specular = D(H) * G(L, V) * F(V, H) / (4 * (N.L) * (N.V))
//
//  - D, the normal distribution function, is the density of facets facing H;
//  - G, the geometric attenuation, is the fraction of those facets neither hidden from the
//    light (shadowing) nor from the eye (masking) by other facets;
//  - F, the Fresnel term, is how much light each facet reflects rather than refracts.
//
// G and the denominator are combined into one visibility term, V = G / (4 (N.L) (N.V)),
// which is cheaper to evaluate and avoids dividing by zero at grazing angles.

// GGX (Trowbridge-Reitz) normal distribution. Compared with older models such as
// Blinn-Phong it has a long tail, which gives highlights the soft glow around a bright core
// that real materials show.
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

// Schlick's approximation of Fresnel reflectance: f0 head on, rising to f90 at grazing
// angles. f90 is 1 (a perfect mirror) for every real material, which is why even rough,
// dark surfaces look shiny when seen nearly edge-on; only a specular weight below 1 lowers
// it (see GetF90).
float3 FresnelSchlick(float3 f0, float f90, float vDotH) {
   const float f = pow(1.0 - vDotH, 5.0);
   return f0 + (f90 - f0) * f;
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
// How much single scattering keeps is already known. The split-sum lookup table (see
// IntegrateBrdf in Ibl.slang) holds the integral of the specular BRDF over the hemisphere,
// split into a part that scales f0 and a part that does not: f0 * A + B. For facets that
// reflect everything (f0 = 1) the Fresnel term is 1 at every angle, so A + B is the
// fraction of light single scattering reflects towards this view direction at this
// roughness, its directional albedo E_ss. The missing 1 - E_ss is what bounces more than
// once.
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
// The same factor is applied to environment lighting and to punctual lights, so a surface
// lit by both stays consistent. Fdez-Aguera 2019 is an alternative for environment
// lighting that models the extra bounces as diffuse light, but it is a different formula
// with a different assumption, and would make the two kinds of light disagree slightly.
// Kulla and Conty 2017 is more accurate, but needs further tables for little visible gain.

// The scale factor for the specular lobe that adds back multiply scattered light.
// specularAlbedo is the split-sum table's (A, B) for this point (see LookUpSpecularAlbedo).
float3 GetSpecularEnergyCompensation(Surface surface, float2 specularAlbedo) {
   const float singleScatteringAlbedo = max(specularAlbedo.x + specularAlbedo.y, 1e-4);
   return 1.0 + GetF0(surface) * (1.0 / singleScatteringAlbedo - 1.0);
}

// The full BRDF for light arriving from direction l (towards the light) and leaving
// towards v (towards the eye), following glTF's reference implementation (glTF 2.0
// specification, appendix B, with KHR_materials_specular's changes), with the specular
// lobe scaled by energyCompensation to add back multiply scattered light (see
// GetSpecularEnergyCompensation).
//
// The material is a blend, by metalness, of two:
//  - a dielectric: a diffuse base under a specular layer. The layer reflects a fraction F
//    of the light, its Fresnel term scaled by the specular weight, and the base diffusely
//    reflects what the layer lets through. KHR_materials_specular takes "what is let
//    through" as 1 minus the largest channel of F, so that a tinted specular color cannot
//    tint the diffuse light with its complement;
//  - a metal: a specular layer alone, with the base color as its Fresnel reflectance.
// Since diffuse color is already zero for metals (GetDiffuseColor), only the specular
// Fresnel terms need blending.
float3 EvaluateBrdf(Surface surface, float3 v, float3 l, float3 energyCompensation) {
   const float3 n = surface.normal;
   const float3 h = normalize(v + l);

   // Clamping N.V away from zero avoids a division by zero in the visibility term where
   // interpolated normals face slightly away from the eye, at silhouettes.
   const float nDotV = max(dot(n, v), 1e-4);
   const float nDotL = saturate(dot(n, l));
   const float nDotH = saturate(dot(n, h));
   const float vDotH = saturate(dot(v, h));

   const float alpha = GetAlpha(surface);
   const float3 dielectricFresnel = surface.specularWeight * FresnelSchlick(GetDielectricF0(surface), 1.0, vDotH);
   const float3 metalFresnel = FresnelSchlick(surface.baseColor, 1.0, vDotH);
   const float3 f = lerp(dielectricFresnel, metalFresnel, surface.metallic);
   const float3 specular = f * DistributionGgx(nDotH, alpha) * VisibilitySmithGgxCorrelated(nDotV, nDotL, alpha) * energyCompensation;

   // Lambertian diffuse reflects equally in all directions. The 1 / pi makes it conserve
   // energy: a white surface reflects exactly the light it receives.
   const float3 diffuse = (1.0 - MaxComponent(dielectricFresnel)) * GetDiffuseColor(surface) / PI;

   return diffuse + specular;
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

// The radiance a surface reflects towards v from one light. The cosine factor, N.L, is
// how much the light spreads out over a surface it hits at an angle (Lambert's cosine law).
// energyCompensation depends only on the surface and the view, so it is computed once per
// pixel for all lights (see GetSpecularEnergyCompensation).
float3 ShadeLight(Surface surface, float3 position, float3 v, Light light, float3 energyCompensation) {
   const LightSample sample = SampleLight(light, position);
   const float nDotL = saturate(dot(surface.normal, sample.directionToLight));
   if (nDotL <= 0.0) {
      return float3(0.0);
   }
   return EvaluateBrdf(surface, v, sample.directionToLight, energyCompensation) * sample.illuminance * nDotL;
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
   // The split-sum scale (red) and bias (green) to F0, by N.V (across) and roughness (down).
   Texture2D brdfLookupTable;
   // The cubes are made in the environment's own space, and its entity turns it in the
   // world, so directions are turned back into that space before looking them up. A
   // rotation, so it is the transpose of the entity's.
   float3x4 worldToEnvironment;
   // The cubes hold relative values: this makes them luminance.
   float intensity;
   SamplerState linearSampler;
};

// The split-sum lookup table's scale (x) and bias (y) to f0 for this surface seen from v.
// Looked up once per pixel: environment lighting uses it for its specular term, and both
// it and the punctual lights for multiple scattering (see GetSpecularEnergyCompensation).
float2 LookUpSpecularAlbedo(Surface surface, float3 v, EnvironmentMaps maps) {
   const float nDotV = max(dot(surface.normal, v), 1e-4);
   return maps.brdfLookupTable.SampleLevel(maps.linearSampler, float2(nDotV, surface.roughness), 0.0).rg;
}

// specularAlbedo is LookUpSpecularAlbedo's result for this surface and v.
float3 ShadeEnvironment(Surface surface, float3 v, EnvironmentMaps maps, float occlusion, float2 specularAlbedo) {
   const float3 n = surface.normal;

   // Diffuse: the irradiance arriving around the normal, times albedo.
   const float3 environmentN = mul(n, maps.worldToEnvironment).xyz;
   const float3 diffuse = GetDiffuseColor(surface) * maps.irradiance.SampleLevel(maps.linearSampler, environmentN, 0.0).rgb;

   // Specular, by the split-sum approximation: the environment seen in the mirror direction
   // through a lobe of this roughness, times the BRDF's integral for this F0, N.V and
   // roughness. Roughness picks the prefiltered level; levels in between are interpolated,
   // since the sampler filters between mip levels too.
   //
   // The lookup table was integrated with Schlick's Fresnel, f0 + (1 - f0) * f, split into
   // a part that scales f0 (red) and a part that does not (green). The green part is the
   // f90 = 1 term, so a lower f90 (a specular weight below 1) scales it in proportion.
   const float3 r = mul(reflect(-v, n), maps.worldToEnvironment).xyz;
   const float level = surface.roughness * float(maps.specularMipCount - 1);
   const float3 prefiltered = maps.specular.SampleLevel(maps.linearSampler, r, level).rgb;
   const float3 singleScattering = GetF0(surface) * specularAlbedo.x + GetF90(surface) * specularAlbedo.y;
   const float3 specular = prefiltered * singleScattering * GetSpecularEnergyCompensation(surface, specularAlbedo);

   // Ambient occlusion only darkens environment light: it says how much of the environment
   // a point can see, and says nothing about a punctual light, which shadows will handle.
   return (diffuse + specular) * (occlusion * maps.intensity);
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
