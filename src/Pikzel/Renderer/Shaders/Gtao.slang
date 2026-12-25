// Ground-truth ambient occlusion (GTAO): how much of the environment each pixel's surface can
// see, from the depth buffer alone.
//
// Jorge Jimenez, Xian-Chun Wu, Angelo Pesce, Adrian Jarabo, "Practical Realtime Strategies for
// Accurate Indirect Occlusion" (SIGGRAPH 2016), with details from Intel's XeGTAO. See
// "Ambient occlusion" in docs/Lighting.md for the method and in docs/SceneRenderer.md for how it
// fits into the frame, and GtaoDepth.slang for the view depth it reads.
//
//   HorizonSearch   view depth          ->  raw, noisy AO
//   Denoise         raw AO, view depth  ->  AO
//   Upsample        half-size AO, view depth  ->  full-size AO
//
// The first two can work at half the image's size (see GtaoConstants::depthLevel), which leaves
// them a quarter of the pixels, and is when the third is needed.
//
// Ambient occlusion is the cosine-weighted fraction of the hemisphere above a point that is not
// blocked:
//
//   A = 1/pi * integral over the hemisphere of V(w) (n . w) dw
//
// where V(w) is 1 if direction w escapes and 0 if it hits something. Under uniform light from
// every direction, it is exactly how much the diffuse light falls, which is why it is the factor
// environment light should be multiplied by.
//
// GTAO splits the hemisphere into slices: half-planes around the view direction v, one for each
// direction phi on the screen. Within a slice, the directions a point can see form one arc,
// between a horizon on each side, so the slice is described by two angles. The horizons are
// found by stepping across the depth buffer, and the cosine-weighted arc between them is then
// integrated exactly (IntegrateArc). Nothing is approximated once the horizons are known: the
// errors come from what a depth buffer cannot show (what is behind the nearest surface, what is
// off screen), and from taking few slices, which the noise and the denoiser handle.
//
// View space is the engine's: right-handed, +Y up, the camera looking down -Z (see
// docs/Renderer.md). Pixel coordinates have +Y down, as textures do.
//
// The layouts must match the GTAO pipelines in SceneRenderer.cpp:
//
//   HorizonSearch   space0  push constants  (b0)  GtaoConstants
//                   space1  descriptor set  (u0)  the raw AO written
//                                           (t0)  the view depth, every mip level
//                                           (s0)  a point sampler, clamped to the edge
//
//   Denoise         space0  push constants  (b0)  GtaoConstants
//                   space1  descriptor set  (u0)  the AO written
//                                           (t0)  the view depth, every mip level
//                                           (t1)  the raw AO
//
//   Upsample        as Denoise, with the denoised half-size AO as t1

// Must match GtaoConstants in SceneRenderer.cpp.
struct GtaoConstants {
   // The view-space x and y, at a distance of 1, of the point at normalised device coordinates
   // (1, 1): aspectRatio / f and 1 / f, where f = 1 / tan(verticalFov / 2). Multiplied by a
   // pixel's device coordinates and its distance, it gives the pixel's view-space x and y.
   float2 viewScale;
   // The world-space distance within which geometry occludes, in metres.
   float radius;
   // How many pixels one metre covers at a distance of one metre: half the height of the level
   // worked on times f. Divided by a distance, the pixels per metre there.
   float pixelsPerMetre;
   // The view depth level the horizon search and the denoiser work on, one pixel for each of its
   // texels: 0 for the image's full size, 1 for half of it. The upsampler goes from level 1 to 0.
   uint depthLevel;
};

static const float s_Pi = 3.14159265;
static const float s_HalfPi = 1.57079633;

// Slices per pixel. The 4x4 noise pattern gives a 4x4 block of pixels 16 different slice
// rotations, which the denoiser averages: 3 slices per pixel become 48 directions.
static const uint s_SliceCount = 3;

// Steps along each side of a slice: about one for every s_PixelsPerStep pixels the search covers
// on screen, within these limits. A fixed count spreads its steps ever further apart as the
// radius grows on screen (a large radius, or a surface near the camera), until thin occluders,
// such as legs, fall between them for some pixels and not their neighbours; the denoiser cannot
// average that away, and it shows as streaks running away from the occluder. Scaling the count
// keeps the spacing about the same, so the cost grows with the search's size on screen instead.
//
// This and s_MaxSearchPixels are in the full-size image's pixels, whatever level is worked on, so
// at half size each search reaches as far, in as many steps, and misses no more between them.
static const uint s_MinStepsPerSide = 4;
static const uint s_MaxStepsPerSide = 12;
static const float s_PixelsPerStep = 16.0;

// The farthest, in pixels, a search reaches on screen. Beyond this, more steps would cost more
// than they are worth, so the search stops short of the radius: very near the camera, occluders
// at the far end of the radius are missed, which errs towards less occlusion.
static const float s_MaxSearchPixels = 256.0;

// Occluders fade out over the outer part of the radius rather than stopping at its edge, so that
// an object moving into range does not pop. The value XeGTAO uses.
static const float s_FalloffRange = 0.615;

// The step from which samples start reading coarser view depth levels: log2 of the step's length
// in pixels, less this, is the level. Up to 8 pixels or so reads level 0. The value XeGTAO uses.
static const float s_MipOffset = 3.3;

// The first step is at least this many pixels from the pixel itself, which would otherwise be
// sampled, uselessly, by short steps on a distant surface.
static const float s_MinStepPixels = 1.3;

// Must match s_SkyViewDepth in GtaoDepth.slang.
static const float s_SkyViewDepth = 1.0e6;

// How far a neighbour may lie off the centre pixel's plane, as a fraction of the centre's
// distance, before the denoiser stops averaging it in.
static const float s_DenoisePlaneTolerance = 0.02;

// The least weight the upsampler gives one of its four texels, as a fraction of its bilinear one:
// too little to matter beside any texel on the pixel's own surface.
static const float s_MinUpsampleWeight = 1.0e-3;

[[vk::push_constant]] ConstantBuffer<GtaoConstants> g_Constants : register(b0, space0);
// The format attribute tells Vulkan what is stored; D3D12 takes it from the view.
[format("r8")] RWTexture2D<float> g_Output : register(u0, space1);
Texture2D<float> g_ViewDepth : register(t0, space1);
// The raw AO for the denoiser; the denoised, half-size AO for the upsampler.
Texture2D<float> g_InputAo : register(t1, space1);
SamplerState g_PointSampler : register(s0, space1);

// ------------------------------------------------------------------------------------
// Positions and normals
// ------------------------------------------------------------------------------------

// The view-space position of the point at a pixel position (in pixels, from the top left
// corner; a pixel's centre is at +0.5) and a distance in front of the camera.
float3 GetViewPosition(float2 pixel, float viewDepth, float2 size) {
   const float2 uv = pixel / size;
   const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
   return float3(ndc * g_Constants.viewScale * viewDepth, -viewDepth);
}

// size is the level's, here and below.
float LoadViewDepth(int2 texel, int2 size, uint level) {
   return g_ViewDepth.Load(int3(clamp(texel, int2(0), size - 1), level));
}

// The view-space position at a texel's centre.
float3 LoadViewPosition(int2 texel, int2 size, uint level) {
   return GetViewPosition(float2(texel) + 0.5, LoadViewDepth(texel, size, level), float2(size));
}

// How much a point at position belongs to the surface at p with normal n: 1 on its tangent plane,
// falling to 0 at tolerance from it. Measured from the plane, rather than by depth alone, so that a
// sloping floor, whose depth changes from pixel to pixel, counts as one surface, while a step to
// another does not.
float GetPlaneWeight(float3 position, float3 p, float3 n, float tolerance) {
   return saturate(1.0 - abs(dot(position - p, n)) / tolerance);
}

// The surface's normal, from the positions of the pixel's neighbours: the cross product of the
// steps to the right and down. On each axis, the step goes to whichever neighbour is nearer in
// depth, which keeps the normal on the pixel's own surface at a silhouette, where the other
// neighbour belongs to something else.
float3 ReconstructNormal(int2 texel, float3 center, int2 size, uint level) {
   const float3 left = LoadViewPosition(texel + int2(-1, 0), size, level);
   const float3 right = LoadViewPosition(texel + int2(1, 0), size, level);
   const float3 up = LoadViewPosition(texel + int2(0, -1), size, level);
   const float3 down = LoadViewPosition(texel + int2(0, 1), size, level);
   const float3 toRight = abs(right.z - center.z) < abs(center.z - left.z) ? right - center : center - left;
   const float3 toDown = abs(down.z - center.z) < abs(center.z - up.z) ? down - center : center - up;
   // Down (-Y) cross right (+X) is +Z, towards the camera, as a visible surface faces.
   return normalize(cross(toDown, toRight));
}

// ------------------------------------------------------------------------------------
// Horizon search
// ------------------------------------------------------------------------------------

// A 4x4 Bayer matrix: 16 values, each once, spread so that neighbours differ as much as
// possible.
static const uint s_Bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

// The cosine-weighted visible arc of a slice, on one side of v, from v to the horizon h, both
// angles measured from v (positive towards the slice's direction on the screen); gamma is the
// angle of the normal projected into the slice. The closed form of the inner integral in the
// GTAO paper:
//
//   a(h) = 1/4 (-cos(2h - gamma) + cos(gamma) + 2h sin(gamma))
//
// With h at gamma +/- pi/2 (no occluder: the horizon is the surface's own tangent plane), and the
// normal facing the camera (gamma = 0), each side gives 1/2, so an open surface's slice sums to 1.
float IntegrateArc(float h, float gamma) {
   return 0.25 * (-cos(2.0 * h - gamma) + cos(gamma) + 2.0 * h * sin(gamma));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void HorizonSearch(uint3 id : SV_DispatchThreadID) {
   const uint level = g_Constants.depthLevel;
   uint width, height, mipCount;
   g_ViewDepth.GetDimensions(level, width, height, mipCount);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const int2 texel = int2(id.xy);
   const int2 size = int2(width, height);
   const float viewDepth = LoadViewDepth(texel, size, level);
   // How many pixels the radius covers here. Below about a pixel, nothing can be found.
   const float radiusPixels = g_Constants.radius * g_Constants.pixelsPerMetre / viewDepth;
   if (viewDepth >= s_SkyViewDepth || radiusPixels < 1.0) {
      g_Output[id.xy] = 1.0;
      return;
   }

   const float2 pixel = float2(texel) + 0.5;
   const float3 p = GetViewPosition(pixel, viewDepth, float2(size));
   const float3 v = normalize(-p);
   const float3 n = ReconstructNormal(texel, p, size, level);

   // This pixel's place in the 4x4 noise pattern: a rotation for its slices, and a jitter for
   // its steps, from a permutation of the same 16 values (7 is coprime with 16).
   const uint noiseIndex = (id.y & 3) * 4 + (id.x & 3);
   const float rotation = (float(s_Bayer[noiseIndex]) + 0.5) / 16.0;
   const float jitter = (float((noiseIndex * 7) & 15) + 0.5) / 16.0;

   // An occluder's weight falls linearly from 1 at radius * (1 - s_FalloffRange) to 0 at the
   // radius: weight = saturate(distance * falloffScale + falloffBias).
   const float falloffScale = -1.0 / (g_Constants.radius * s_FalloffRange);
   const float falloffBias = 1.0 / s_FalloffRange;
   // The full-size image's pixels, along each axis, that one of this level's covers.
   const float pixelScale = float(1u << level);
   const float searchPixels = min(radiusPixels, s_MaxSearchPixels / pixelScale);
   const uint stepsPerSide = clamp(uint(ceil(searchPixels * pixelScale / s_PixelsPerStep)), s_MinStepsPerSide, s_MaxStepsPerSide);
   const float minStep = s_MinStepPixels / searchPixels;
   // Levels coarser than the one worked on.
   const float maxMip = float(mipCount - 1 - level);

   float visibility = 0.0;
   for (uint slice = 0; slice < s_SliceCount; ++slice) {
      // The slice's direction on the screen, in pixels (+Y down), and in view space (+Y up).
      // The view-space direction is taken parallel to the image plane, as a step across the
      // screen nearly is.
      const float phi = (float(slice) + rotation) * (s_Pi / float(s_SliceCount));
      const float2 omega = float2(cos(phi), sin(phi));
      const float3 direction = float3(omega.x, -omega.y, 0.0);

      // The slice plane holds v and t, the direction made perpendicular to v; angles in it are
      // measured from v, positive towards t. The normal, projected into the plane, has length
      // projectedLength and angle gamma.
      const float3 t = normalize(direction - dot(direction, v) * v);
      const float3 axis = cross(v, t);
      const float3 projectedNormal = n - axis * dot(n, axis);
      const float projectedLength = length(projectedNormal);
      const float cosGamma = saturate(dot(projectedNormal, v) / max(projectedLength, 1e-6));
      const float gamma = sign(dot(projectedNormal, t)) * acos(cosGamma);

      // The highest horizon found so far on each side, as the cosine of its angle from v. They
      // start at the surface's own tangent plane, gamma +/- pi/2: the hemisphere's edge, which
      // nothing below the surface can raise.
      const float lowCosPositive = cos(gamma + s_HalfPi);
      const float lowCosNegative = cos(gamma - s_HalfPi);
      float horizonCosPositive = lowCosPositive;
      float horizonCosNegative = lowCosNegative;

      for (uint step = 0; step < stepsPerSide; ++step) {
         // Steps squared, so they bunch up near the pixel, where occluders matter most, and
         // jittered per pixel, so neighbours sample between each other's steps. Rounded to
         // whole pixels, so samples land on texel centres.
         float s = (float(step) + jitter) / float(stepsPerSide);
         s = s * s + minStep;
         const float2 offset = round(s * searchPixels * omega);
         const float mip = clamp(log2(length(offset)) - s_MipOffset, 0.0, maxMip);

         for (int side = 0; side < 2; ++side) {
            const float2 samplePixel = side == 0 ? pixel + offset : pixel - offset;
            const float sampleDepth = g_ViewDepth.SampleLevel(g_PointSampler, samplePixel / float2(size), float(level) + mip);
            const float3 delta = GetViewPosition(samplePixel, sampleDepth, float2(size)) - p;
            const float distance = length(delta);
            // A distant sample fades towards the lowest horizon, as if nothing were there.
            const float weight = saturate(distance * falloffScale + falloffBias);
            const float low = side == 0 ? lowCosPositive : lowCosNegative;
            const float horizonCos = lerp(low, dot(delta, v) / max(distance, 1e-6), weight);
            if (side == 0) {
               horizonCosPositive = max(horizonCosPositive, horizonCos);
            } else {
               horizonCosNegative = max(horizonCosNegative, horizonCos);
            }
         }
      }

      // The horizons as angles from v, on either side, kept within the hemisphere around the
      // projected normal, then the visible arc between them.
      float h0 = -acos(clamp(horizonCosNegative, -1.0, 1.0));
      float h1 = acos(clamp(horizonCosPositive, -1.0, 1.0));
      h0 = gamma + max(h0 - gamma, -s_HalfPi);
      h1 = gamma + min(h1 - gamma, s_HalfPi);
      visibility += projectedLength * (IntegrateArc(h0, gamma) + IntegrateArc(h1, gamma));
   }
   g_Output[id.xy] = saturate(visibility / float(s_SliceCount));
}

// ------------------------------------------------------------------------------------
// Denoising
// ------------------------------------------------------------------------------------

// Averages the raw AO over one period of the 4x4 noise pattern, so that every pixel sees all 16
// slice rotations. A 5x5 kernel with half weights on its outer rows and columns covers each of
// the pattern's 16 cells exactly once in total (the two outer taps on an axis are 4 apart, so in
// the same cell), and, unlike a 4x4 box, is centred on the pixel.
//
// A neighbour only counts if it lies near the centre pixel's tangent plane (see GetPlaneWeight).
// Next to an edge, the pattern is not fully averaged, and may show faintly.
[shader("compute")]
[numthreads(8, 8, 1)]
void Denoise(uint3 id : SV_DispatchThreadID) {
   const uint level = g_Constants.depthLevel;
   uint width, height, mipCount;
   g_ViewDepth.GetDimensions(level, width, height, mipCount);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const int2 texel = int2(id.xy);
   const int2 size = int2(width, height);
   const float viewDepth = LoadViewDepth(texel, size, level);
   if (viewDepth >= s_SkyViewDepth) {
      g_Output[id.xy] = 1.0;
      return;
   }
   const float3 p = GetViewPosition(float2(texel) + 0.5, viewDepth, float2(size));
   const float3 n = ReconstructNormal(texel, p, size, level);
   const float tolerance = s_DenoisePlaneTolerance * viewDepth;

   float aoSum = 0.0;
   float weightSum = 0.0;
   for (int y = -2; y <= 2; ++y) {
      for (int x = -2; x <= 2; ++x) {
         const int2 neighbour = clamp(texel + int2(x, y), int2(0), size - 1);
         const float3 position = LoadViewPosition(neighbour, size, level);
         const float kernel = (abs(x) == 2 ? 0.5 : 1.0) * (abs(y) == 2 ? 0.5 : 1.0);
         const float weight = kernel * GetPlaneWeight(position, p, n, tolerance);
         aoSum += g_InputAo.Load(int3(neighbour, 0)) * weight;
         weightSum += weight;
      }
   }
   // The centre lies on its own plane, so weightSum is at least 1.
   g_Output[id.xy] = aoSum / weightSum;
}

// ------------------------------------------------------------------------------------
// Upsampling
// ------------------------------------------------------------------------------------

// Enlarges half-size AO to the image's size. Ordinary bilinear filtering blends the four nearest
// texels by how close they are, which at a silhouette would smear one surface's AO over another: a
// dark halo around a character in front of a corner, say. So this is a joint bilateral filter: each
// texel also counts by how near it lies to the pixel's own surface, which the full-size depth
// gives. Edges then stay as sharp as the image, and only the AO within a surface, which changes
// slowly, comes from fewer pixels.
//
// Something too thin for the half-size depth to hold has none of the four on its surface. Their
// weights are then all at their least, which leaves plain bilinear filtering.
[shader("compute")]
[numthreads(8, 8, 1)]
void Upsample(uint3 id : SV_DispatchThreadID) {
   uint width, height, mipCount;
   g_ViewDepth.GetDimensions(0, width, height, mipCount);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const int2 texel = int2(id.xy);
   const int2 size = int2(width, height);
   const float viewDepth = LoadViewDepth(texel, size, 0);
   if (viewDepth >= s_SkyViewDepth) {
      g_Output[id.xy] = 1.0;
      return;
   }
   const float3 p = GetViewPosition(float2(texel) + 0.5, viewDepth, float2(size));
   const float3 n = ReconstructNormal(texel, p, size, 0);
   const float tolerance = s_DenoisePlaneTolerance * viewDepth;

   uint halfWidth, halfHeight;
   g_ViewDepth.GetDimensions(1, halfWidth, halfHeight, mipCount);
   const int2 halfSize = int2(halfWidth, halfHeight);
   // The pixel's centre among the centres of the half-size texels.
   const float2 halfTexel = (float2(texel) + 0.5) * 0.5 - 0.5;
   const int2 base = int2(floor(halfTexel));
   const float2 fraction = halfTexel - float2(base);

   float aoSum = 0.0;
   float weightSum = 0.0;
   for (int y = 0; y < 2; ++y) {
      for (int x = 0; x < 2; ++x) {
         const int2 neighbour = clamp(base + int2(x, y), int2(0), halfSize - 1);
         // Half-size texel i covers pixels 2i and 2i + 1, so its centre is at 2i + 1 in pixels.
         const float3 position = GetViewPosition(float2(neighbour) * 2.0 + 1.0, LoadViewDepth(neighbour, halfSize, 1), float2(size));
         const float bilinear = (x == 0 ? 1.0 - fraction.x : fraction.x) * (y == 0 ? 1.0 - fraction.y : fraction.y);
         const float weight = bilinear * max(GetPlaneWeight(position, p, n, tolerance), s_MinUpsampleWeight);
         aoSum += g_InputAo.Load(int3(neighbour, 0)) * weight;
         weightSum += weight;
      }
   }
   g_Output[id.xy] = aoSum / weightSum;
}
