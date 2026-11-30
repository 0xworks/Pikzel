// Earth's atmosphere: how sunlight is scattered and absorbed on its way through the air. The
// sky's lookup tables (AtmosphereLuts.slang) and the skybox (Skybox.slang) are made from it. See
// "Atmosphere" in docs/Lighting.md.
//
// The technique is Sebastien Hillaire's, "A Scalable and Production Ready Sky and Atmosphere
// Rendering Technique" (EGSR 2020), which Unreal's SkyAtmosphere uses. The atmosphere itself, its
// air, haze and ozone and the planet under them, is the one Bruneton's "Precomputed Atmospheric
// Scattering" (2008, revised 2017) uses for Earth. Like Pbr.slang, this file holds maths only,
// nothing about resource binding.
//
// Units and frame
// ---------------
// Distances are in kilometres, and coefficients per kilometre, which keeps the numbers near 1.
// Positions are relative to the planet's centre, in the engine's world orientation (y up). The
// viewer stands at x = z = 0, VIEWER_ALTITUDE above the ground. A point's altitude is its
// distance from the centre minus the planet's radius, and its own up is the direction from the
// centre: over the hundreds of kilometres a ray near the horizon travels, the ground curves away
// beneath it, which is why the sky near the horizon is so much brighter and paler than overhead.
//
// The medium
// ----------
// Three things in the air interact with light:
//
//  - Air molecules scatter light (Rayleigh scattering) in proportion to 1 / wavelength^4, so blue
//    about five times as much as red. Light scattered towards the eye from all over the sky is
//    therefore blue; light that has crossed a lot of air, such as the setting sun's, has lost its
//    blue and is red. They absorb nothing.
//  - Aerosols, here called haze (dust, water droplets, smoke), scatter all wavelengths alike (Mie
//    scattering), strongly forwards, making the white glow around the sun, and absorb a little.
//  - Ozone absorbs but does not scatter. Its absorption peaks in orange light, which gives the
//    sky overhead its deep blue just after sunset, when the light reaching it has crossed the
//    ozone layer edgeways.
//
// Each thins out with altitude: air and haze exponentially, with scale heights of 8 km and 1.2 km
// (the altitudes over which their density falls by a factor of e), and ozone in a layer around
// 25 km. Extinction is what is lost along a path, by scattering out of it or absorption, so
// light crossing distance d of a medium keeps exp(-extinction * d) of itself: its transmittance.

import Pbr;

// The constants that determine transmittance are mirrored in Atmosphere.cpp, which computes the
// sun's transmittance on the CPU (ComputeSunTransmittance). Change both together.
static const float PLANET_RADIUS = 6360.0;
static const float ATMOSPHERE_RADIUS = 6460.0;

// The viewer is always this far above the ground: 10 m, as in Hillaire's implementation, so that
// rays just below the horizon do not start exactly on the ground. The camera's own height is not
// used yet. Over the heights a game camera has it changes the sky imperceptibly; it matters to
// aerial perspective, which is not built yet, and to flying high above the ground.
static const float VIEWER_ALTITUDE = 0.01;

static const float3 RAYLEIGH_SCATTERING = float3(5.802, 13.558, 33.1) * 1e-3;
static const float RAYLEIGH_SCALE_HEIGHT = 8.0;
static const float MIE_SCATTERING = 3.996e-3;
static const float MIE_ABSORPTION = 0.444e-3;
static const float MIE_SCALE_HEIGHT = 1.2;
// The haze's anisotropy: 0 scatters equally in all directions, 1 only straight on.
static const float MIE_ANISOTROPY = 0.8;
static const float3 OZONE_ABSORPTION = float3(0.650, 1.881, 0.085) * 1e-3;
static const float OZONE_CENTRE_ALTITUDE = 25.0;
static const float OZONE_HALF_WIDTH = 15.0;

// The sun's disc, seen from Earth, is 0.533 degrees across.
static const float SUN_ANGULAR_RADIUS = 0.004654;

// What the atmosphere contains at one point.
struct Medium {
   float3 rayleighScattering;
   float mieScattering;
   float3 extinction;
};

// The medium at an altitude, for an atmosphere with airDensity times Earth's air and haze times
// its haze (see SkyLight).
Medium SampleMedium(const float altitude, const float airDensity, const float haze) {
   const float rayleighDensity = airDensity * exp(-altitude / RAYLEIGH_SCALE_HEIGHT);
   const float mieDensity = haze * exp(-altitude / MIE_SCALE_HEIGHT);
   const float ozoneDensity = max(0.0, 1.0 - abs(altitude - OZONE_CENTRE_ALTITUDE) / OZONE_HALF_WIDTH);
   Medium medium;
   medium.rayleighScattering = RAYLEIGH_SCATTERING * rayleighDensity;
   medium.mieScattering = MIE_SCATTERING * mieDensity;
   medium.extinction = medium.rayleighScattering + (MIE_SCATTERING + MIE_ABSORPTION) * mieDensity + OZONE_ABSORPTION * ozoneDensity;
   return medium;
}

// Phase functions: of the light a particle scatters, the fraction per steradian that goes off at
// angle theta from the direction it was travelling. Each integrates to 1 over the sphere.
//
// Rayleigh scattering is symmetric, forwards and backwards, and twice as strong along the light's
// path as across it.
float RayleighPhase(const float cosTheta) {
   return 3.0 / (16.0 * PI) * (1.0 + cosTheta * cosTheta);
}

// Cornette and Shanks's phase function for haze, a Henyey-Greenstein lobe made more realistic by
// Rayleigh's (1 + cos^2) term, as Hillaire and Bruneton use.
float MiePhase(const float cosTheta) {
   const float g = MIE_ANISOTROPY;
   const float g2 = g * g;
   const float k = 3.0 / (8.0 * PI) * (1.0 - g2) / (2.0 + g2);
   return k * (1.0 + cosTheta * cosTheta) / pow(1.0 + g2 - 2.0 * g * cosTheta, 1.5);
}

// The distance along a ray, from origin in a unit direction, to where it first meets the sphere
// of this radius around the planet's centre, or -1 if it never does. A ray starting inside the
// sphere meets it on the way out.
float RaySphereNearest(const float3 origin, const float3 direction, const float radius) {
   const float b = dot(origin, direction);
   const float c = dot(origin, origin) - radius * radius;
   const float discriminant = b * b - c;
   if (discriminant < 0.0) {
      return -1.0;
   }
   const float root = sqrt(discriminant);
   const float farDistance = -b + root;
   if (farDistance < 0.0) {
      return -1.0;
   }
   const float nearDistance = -b - root;
   return nearDistance >= 0.0 ? nearDistance : farDistance;
}

// A lookup table is read with linear filtering, which interpolates between texel centres. These
// map a parameter in [0, 1] to and from the range between the first and last texel's centres, so
// that the parameter's extremes (straight up, the top of the atmosphere) fall exactly on texels
// rather than being blended with clamped edges.
float UnitToTexelRange(const float unit, const float size) {
   return 0.5 / size + unit * (1.0 - 1.0 / size);
}

float TexelRangeToUnit(const float u, const float size) {
   return (u - 0.5 / size) / (1.0 - 1.0 / size);
}

// Transmittance lookup table
// --------------------------
// The transmittance from a point to the top of the atmosphere, in a direction, depends only on
// the point's distance from the centre, r, and the cosine of the direction's angle from the
// point's up, mu. Bruneton's mapping of (r, mu) to the table:
//
//  - v is the distance to the horizon, rho, as a fraction of the longest one, H, from the top of
//    the atmosphere. It packs texels close to the ground, where the air is densest.
//  - u is the distance to the top of the atmosphere along the ray, between the shortest (straight
//    up) and longest (to the horizon) possible from r. That spends texels near the horizon,
//    where transmittance changes fastest.
//
// The table is only valid for rays that do not hit the ground, which callers make sure of.
static const float HORIZON_LIMIT = sqrt(ATMOSPHERE_RADIUS * ATMOSPHERE_RADIUS - PLANET_RADIUS * PLANET_RADIUS);

float2 TransmittanceLutUv(const float r, const float mu) {
   const float rho = sqrt(max(r * r - PLANET_RADIUS * PLANET_RADIUS, 0.0));
   const float discriminant = r * r * (mu * mu - 1.0) + ATMOSPHERE_RADIUS * ATMOSPHERE_RADIUS;
   const float rayLength = max(-r * mu + sqrt(max(discriminant, 0.0)), 0.0);
   const float minDistance = ATMOSPHERE_RADIUS - r;
   const float maxDistance = rho + HORIZON_LIMIT;
   return float2((rayLength - minDistance) / (maxDistance - minDistance), rho / HORIZON_LIMIT);
}

// The inverse of TransmittanceLutUv: the r and mu a texel is for.
void TransmittanceLutParameters(const float2 uv, out float r, out float mu) {
   const float rho = HORIZON_LIMIT * uv.y;
   r = sqrt(rho * rho + PLANET_RADIUS * PLANET_RADIUS);
   const float minDistance = ATMOSPHERE_RADIUS - r;
   const float maxDistance = rho + HORIZON_LIMIT;
   const float rayLength = minDistance + uv.x * (maxDistance - minDistance);
   // The law of cosines, in the triangle of the centre, the point and the ray's exit.
   mu = rayLength == 0.0 ? 1.0 : (HORIZON_LIMIT * HORIZON_LIMIT - rho * rho - rayLength * rayLength) / (2.0 * r * rayLength);
   mu = clamp(mu, -1.0, 1.0);
}

float3 SampleTransmittance(const Texture2D lut, const SamplerState lutSampler, const float r, const float mu) {
   return lut.SampleLevel(lutSampler, TransmittanceLutUv(r, mu), 0.0).rgb;
}

// Multiple scattering lookup table
// --------------------------------
// The light scattered more than once arriving at a point, per unit of sun illuminance, by the
// point's altitude (v) and the cosine of the sun's angle from its up (u). See
// MultipleScatteringLut in AtmosphereLuts.slang.
float3 SampleMultipleScattering(const Texture2D lut, const SamplerState lutSampler, const float r, const float cosSunZenith) {
   float width, height;
   lut.GetDimensions(width, height);
   const float2 unit = float2(cosSunZenith * 0.5 + 0.5, (r - PLANET_RADIUS) / (ATMOSPHERE_RADIUS - PLANET_RADIUS));
   const float2 uv = float2(UnitToTexelRange(unit.x, width), UnitToTexelRange(saturate(unit.y), height));
   return lut.SampleLevel(lutSampler, uv, 0.0).rgb;
}

// Sky-view lookup table
// ---------------------
// The sky as the viewer sees it, by direction. The atmosphere is the same all around the
// vertical, so a direction needs only two numbers: its angle from the zenith, and its azimuth
// relative to the sun's (whose sign does not matter, by symmetry).
//
// v is the zenith angle, the top half of the table above the horizon and the bottom half below
// it, each squared towards the horizon, where the sky changes fastest. u is the square root of
// the azimuth's (1 - cos) / 2, which spends more texels towards the sun, where the haze's glow
// is. The horizon is where the ground starts: below it from VIEWER_ALTITUDE, by the angle the
// planet's curve leaves.
void HorizonAngles(const float viewHeight, out float zenithToHorizon, out float horizonToNadir) {
   const float cosBeta = sqrt(max(viewHeight * viewHeight - PLANET_RADIUS * PLANET_RADIUS, 0.0)) / viewHeight;
   horizonToNadir = acos(cosBeta);
   zenithToHorizon = PI - horizonToNadir;
}

float2 SkyViewLutUv(const bool isGroundHit, const float cosViewZenith, const float cosAzimuth, const float viewHeight, const float2 size) {
   float zenithToHorizon, horizonToNadir;
   HorizonAngles(viewHeight, zenithToHorizon, horizonToNadir);
   const float viewZenith = acos(clamp(cosViewZenith, -1.0, 1.0));
   float v;
   if (!isGroundHit) {
      const float coord = 1.0 - sqrt(saturate(1.0 - viewZenith / zenithToHorizon));
      v = 0.5 * coord;
   } else {
      const float coord = sqrt(saturate((viewZenith - zenithToHorizon) / horizonToNadir));
      v = 0.5 + 0.5 * coord;
   }
   const float u = sqrt(saturate(0.5 - 0.5 * cosAzimuth));
   return float2(UnitToTexelRange(u, size.x), UnitToTexelRange(v, size.y));
}

// Where a world direction is in the sky-view table, for the viewer, with the sun in sunDirection
// (a unit vector, world space). The table's two coordinates are the angle from the zenith, and the
// azimuth from the sun's, measured between the two directions' horizontal parts. Looking straight
// up or down, or with the sun overhead, any azimuth gives the same sky. isGroundHit says whether
// the direction is below the horizon.
float2 SkyViewLutUvForDirection(const float3 direction, const float3 sunDirection, const float2 size, out bool isGroundHit) {
   const float viewHeight = PLANET_RADIUS + VIEWER_ALTITUDE;
   isGroundHit = RaySphereNearest(float3(0.0, viewHeight, 0.0), direction, PLANET_RADIUS) >= 0.0;
   const float lengths = length(direction.xz) * length(sunDirection.xz);
   const float cosAzimuth = lengths > 1e-6 ? dot(direction.xz, sunDirection.xz) / lengths : 1.0;
   return SkyViewLutUv(isGroundHit, direction.y, cosAzimuth, viewHeight, size);
}

// The inverse of SkyViewLutUv: the direction a texel is for.
void SkyViewLutParameters(const float2 uv, const float viewHeight, const float2 size, out float cosViewZenith, out float cosAzimuth) {
   const float2 unit = float2(TexelRangeToUnit(uv.x, size.x), TexelRangeToUnit(uv.y, size.y));
   float zenithToHorizon, horizonToNadir;
   HorizonAngles(viewHeight, zenithToHorizon, horizonToNadir);
   float viewZenith;
   if (unit.y < 0.5) {
      const float coord = 1.0 - 2.0 * unit.y;
      viewZenith = zenithToHorizon * (1.0 - coord * coord);
   } else {
      const float coord = 2.0 * unit.y - 1.0;
      viewZenith = zenithToHorizon + horizonToNadir * coord * coord;
   }
   cosViewZenith = cos(viewZenith);
   cosAzimuth = 1.0 - 2.0 * unit.x * unit.x;
}

// Scattering along a ray
// ----------------------
// What a ray march along a view ray found.
struct ScatteredLight {
   // The light scattered towards the ray's origin along it, and, where the ray hits the ground,
   // the light the ground reflects.
   float3 luminance;
   // For the multiple scattering table only: the fraction of light arriving uniformly from all
   // directions that is scattered back towards the origin along the ray (Hillaire's f_ms, before
   // averaging over directions).
   float3 transfer;
};

// Marches along a ray from origin, in a unit direction, until it leaves the atmosphere or hits
// the ground, adding up the sunlight scattered towards origin at each step: the sunlight that
// reaches the step (through the atmosphere above it, unless the planet is in the way), times how
// much the medium there scatters towards the origin, times the transmittance back to the origin.
//
// For the multiple scattering table (isMultipleScatteringTable), light is scattered with a uniform
// phase function, and no multiple scattering is added, since that is what is being computed; the
// multiple scattering table is not read then. Otherwise, each step also adds the light scattered
// more than once, from that table.
ScatteredLight IntegrateScattering(
   const float3 origin, const float3 direction, const float3 sunDirection, const float3 sunIlluminance,
   const float airDensity, const float haze, const float3 groundAlbedo, const uint stepCount, const bool isMultipleScatteringTable,
   const Texture2D transmittanceLut, const Texture2D multipleScatteringLut, const SamplerState lutSampler
) {
   ScatteredLight result = {};
   const float groundDistance = RaySphereNearest(origin, direction, PLANET_RADIUS);
   const bool isGroundHit = groundDistance >= 0.0;
   const float rayLength = isGroundHit ? groundDistance : RaySphereNearest(origin, direction, ATMOSPHERE_RADIUS);
   if (rayLength <= 0.0) {
      return result;
   }

   const float cosTheta = dot(direction, sunDirection);
   const float uniformPhase = 1.0 / (4.0 * PI);
   const float rayleighPhase = isMultipleScatteringTable ? uniformPhase : RayleighPhase(cosTheta);
   const float miePhase = isMultipleScatteringTable ? uniformPhase : MiePhase(cosTheta);

   float3 throughput = 1.0;
   float previousDistance = 0.0;
   for (uint stepIndex = 0; stepIndex < stepCount; ++stepIndex) {
      // The steps grow with the square of their index: short near the origin, where the air is
      // densest for a ray from the ground, and long far away, where most rays are high up in thin
      // air. The medium is sampled at each step's midpoint.
      const float fraction = float(stepIndex + 1) / float(stepCount);
      const float stepEnd = rayLength * fraction * fraction;
      const float stepLength = stepEnd - previousDistance;
      const float3 position = origin + direction * (previousDistance + 0.5 * stepLength);
      previousDistance = stepEnd;

      const float r = length(position);
      const float cosSunZenith = dot(sunDirection, position / r);
      const Medium medium = SampleMedium(r - PLANET_RADIUS, airDensity, haze);
      const float3 stepTransmittance = exp(-medium.extinction * stepLength);

      // The planet's shadow. Testing against a sphere 10 m smaller keeps points on the ground from
      // shadowing themselves.
      const float sunVisibility = RaySphereNearest(position, sunDirection, PLANET_RADIUS - 0.01) >= 0.0 ? 0.0 : 1.0;
      const float3 sunTransmittance = SampleTransmittance(transmittanceLut, lutSampler, r, cosSunZenith);
      const float3 scattering = medium.rayleighScattering + medium.mieScattering;
      const float3 singleScattering = sunVisibility * sunTransmittance * (medium.rayleighScattering * rayleighPhase + medium.mieScattering * miePhase);
      const float3 multipleScattering = isMultipleScatteringTable ? 0.0 : SampleMultipleScattering(multipleScatteringLut, lutSampler, r, cosSunZenith) * scattering;

      // The light scattered in at each point of the step is dimmed on its way to the step's start
      // by the medium in between. Integrated over the step, with the medium taken as constant
      // across it: the integral of S exp(-extinction x) dx over the step's length, S (1 -
      // stepTransmittance) / extinction. Hillaire's "energy-conserving" integration: unlike
      // multiplying S by the step's length, it never adds more light than the step can let
      // through, however long it is.
      const float3 extinction = max(medium.extinction, 1e-9);
      const float3 stepIntegral = (1.0 - stepTransmittance) / extinction;
      result.luminance += throughput * sunIlluminance * (singleScattering + multipleScattering) * stepIntegral;
      if (isMultipleScatteringTable) {
         result.transfer += throughput * scattering * stepIntegral;
      }
      throughput *= stepTransmittance;
   }

   // A Lambertian ground reflects albedo / pi of the illuminance it receives, per steradian. It
   // receives the sun's light through the atmosphere, more the higher the sun.
   if (isGroundHit) {
      const float3 groundPosition = origin + direction * rayLength;
      const float cosSunZenith = dot(sunDirection, normalize(groundPosition));
      const float3 sunTransmittance = SampleTransmittance(transmittanceLut, lutSampler, PLANET_RADIUS, cosSunZenith);
      result.luminance += throughput * sunIlluminance * sunTransmittance * saturate(cosSunZenith) * groundAlbedo / PI;
   }
   return result;
}
