// Physically based shading: the glTF metallic-roughness BRDF, punctual lights, a simple
// ambient term and tone mapping.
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
};

// Reflectance at normal incidence (looking straight at the surface). Nearly every
// dielectric reflects about 4% of light head-on, which glTF fixes as the value for all of
// them. Metals reflect much more, tinted by their color, and have no diffuse reflection at
// all: light that enters a metal is absorbed.
float3 GetF0(Surface surface) {
   return lerp(float3(0.04), surface.baseColor, surface.metallic);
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

// Schlick's approximation of Fresnel reflectance: F0 head on, rising to 1 (a perfect
// mirror) at grazing angles. This is why even rough, dark surfaces look shiny when seen
// nearly edge-on.
float3 FresnelSchlick(float3 f0, float vDotH) {
   const float f = pow(1.0 - vDotH, 5.0);
   return f0 + (1.0 - f0) * f;
}

// The full BRDF for light arriving from direction l (towards the light) and leaving
// towards v (towards the eye), following glTF's reference implementation (glTF 2.0
// specification, appendix B): light that the Fresnel term does not reflect specularly is
// available for diffuse reflection.
float3 EvaluateBrdf(Surface surface, float3 v, float3 l) {
   const float3 n = surface.normal;
   const float3 h = normalize(v + l);

   // Clamping N.V away from zero avoids a division by zero in the visibility term where
   // interpolated normals face slightly away from the eye, at silhouettes.
   const float nDotV = max(dot(n, v), 1e-4);
   const float nDotL = saturate(dot(n, l));
   const float nDotH = saturate(dot(n, h));
   const float vDotH = saturate(dot(v, h));

   const float alpha = GetAlpha(surface);
   const float3 f = FresnelSchlick(GetF0(surface), vDotH);
   const float3 specular = f * DistributionGgx(nDotH, alpha) * VisibilitySmithGgxCorrelated(nDotV, nDotL, alpha);

   // Lambertian diffuse reflects equally in all directions. The 1 / pi makes it conserve
   // energy: a white surface reflects exactly the light it receives.
   const float3 diffuse = (1.0 - f) * GetDiffuseColor(surface) / PI;

   return diffuse + specular;
}

// ------------------------------------------------------------------------------------
// Punctual lights
// ------------------------------------------------------------------------------------

static const uint LIGHT_TYPE_DIRECTIONAL = 0;
static const uint LIGHT_TYPE_POINT = 1;
static const uint LIGHT_TYPE_SPOT = 2;

// One light, in world space, as the CPU prepares it (see GpuLight in Main.cpp). 64 bytes.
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
float3 ShadeLight(Surface surface, float3 position, float3 v, Light light) {
   const LightSample sample = SampleLight(light, position);
   const float nDotL = saturate(dot(surface.normal, sample.directionToLight));
   if (nDotL <= 0.0) {
      return float3(0.0);
   }
   return EvaluateBrdf(surface, v, sample.directionToLight) * sample.illuminance * nDotL;
}

// ------------------------------------------------------------------------------------
// Ambient light
// ------------------------------------------------------------------------------------
//
// Light that does not come straight from a light: from the sky, and bounced off other
// surfaces. Without it, everything facing away from the lights is black. This is a
// placeholder for image-based lighting and global illumination: the environment is a
// "hemisphere", one luminance above the horizon (the sky) blending into another below it
// (the ground), in candela per square metre.

float3 SampleHemisphere(float3 skyLuminance, float3 groundLuminance, float3 direction) {
   return lerp(groundLuminance, skyLuminance, direction.y * 0.5 + 0.5);
}

// How much of the environment the specular lobe reflects, integrated over all directions,
// as a function of F0, roughness and N.V. Image-based lighting usually reads this from a
// precomputed 2D table (the "split sum" approximation, Karis 2013). This is an analytic fit
// of that table, from Karis 2014, "Physically Based Shading on Mobile", good enough for an
// environment as smooth as a hemisphere.
float3 EnvironmentBrdfApprox(float3 f0, float roughness, float nDotV) {
   const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
   const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
   const float4 r = roughness * c0 + c1;
   const float a004 = min(r.x * r.x, exp2(-9.28 * nDotV)) * r.x + r.y;
   const float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
   return f0 * ab.x + ab.y;
}

// Diffuse reflection of the environment: a Lambertian surface under a sky of uniform
// luminance L receives pi * L lux, and reflects albedo / pi of it, so it shows albedo * L.
// Specular reflection: the environment seen in the mirror direction, weighted by how much
// the specular lobe reflects.
float3 ShadeAmbient(Surface surface, float3 v, float3 skyLuminance, float3 groundLuminance, float occlusion) {
   const float3 n = surface.normal;
   const float nDotV = max(dot(n, v), 1e-4);
   const float3 r = reflect(-v, n);

   const float3 diffuse = GetDiffuseColor(surface) * SampleHemisphere(skyLuminance, groundLuminance, n);
   const float3 specular = EnvironmentBrdfApprox(GetF0(surface), surface.roughness, nDotV) * SampleHemisphere(skyLuminance, groundLuminance, r);

   // Ambient occlusion only darkens ambient light: it says how much of the environment a
   // point can see, and says nothing about a punctual light, which shadows will handle.
   return (diffuse + specular) * occlusion;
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
