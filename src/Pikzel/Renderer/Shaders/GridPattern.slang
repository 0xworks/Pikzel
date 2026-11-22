// Procedural grid lines and checkerboards, worked out from a pixel's position rather than read
// from a texture, so that they stay sharp up close and never repeat a texture's pixels.
//
// Used by materials with a grid pattern (see Model.slang, and "Grid pattern" in
// docs/Lighting.md) and by the editor's ground grid (PikzelEd/ViewportGrid.slang). Like Pbr.slang
// it holds maths only, nothing about resource binding.
//
// Antialiasing
// ------------
// A pattern computed per pixel has no mip maps to fall back on, so the functions here filter
// themselves, from the screen-space derivatives of their coordinates (how far the coordinate
// moves from one pixel to the next). They take derivatives, so they must be called where every
// pixel of a 2x2 quad runs them: not inside a branch that differs between neighbouring pixels.
// A branch that goes the same way for a whole draw, such as on a material's features, is fine.

// The coverage of the lines through each axis's integer coordinates, per axis, before they are
// combined: x for the lines of constant uv.x, y for those of constant uv.y. lineWidth is a
// fraction of a cell.
//
// This is Ben Golus's "pristine grid" (https://bgolus.medium.com/the-best-darn-grid-shader-yet-727f9278b9d8).
// A line has a fixed width in grid units. Where that is less than a pixel, the line is drawn one
// pixel wide and faded in proportion, so its coverage stays what the true width would give. Far
// away, where a cell shrinks below a couple of pixels and separate lines would only alias into
// moire, the grid fades to that same coverage as a flat tone. Each axis is measured separately,
// so lines seen at a grazing angle are treated by how thin they look along their width, not
// along their length.
float2 PristineGridLines(const float2 uv, const float2 lineWidth) {
   // How far uv moves per pixel, along each axis of the grid.
   const float4 uvDdxy = float4(ddx(uv), ddy(uv));
   const float2 uvDeriv = float2(length(uvDdxy.xz), length(uvDdxy.yw));

   // Lines wider than half a cell are drawn as the gaps between narrower ones, inverted, so
   // that the clamp below works the same way for both.
   const bool2 isInverted = lineWidth > 0.5;
   const float2 targetWidth = select(isInverted, 1.0 - lineWidth, lineWidth);
   // At least a pixel wide, so the line never breaks up, and at most half a cell.
   const float2 drawWidth = clamp(targetWidth, uvDeriv, 0.5);
   // A pixel and a half of smoothing on each side.
   const float2 lineAa = max(uvDeriv, 0.000001) * 1.5;

   // Distance from the nearest line, as a fraction of half a cell: 0 on a line, 1 midway.
   float2 gridUv = abs(frac(uv) * 2.0 - 1.0);
   gridUv = select(isInverted, gridUv, 1.0 - gridUv);
   float2 lines = smoothstep(drawWidth + lineAa, drawWidth - lineAa, gridUv);
   // A line drawn wider than its true width fades to keep the same coverage.
   lines *= saturate(targetWidth / drawWidth);
   // As a cell shrinks from two pixels to one, fade to the flat coverage the lines average to.
   lines = lerp(lines, targetWidth, saturate(uvDeriv * 2.0 - 1.0));
   return select(isInverted, 1.0 - lines, lines);
}

// Lines of both axes combined: where they cross, coverage adds without going over 1.
float PristineGrid(const float2 uv, const float lineWidth) {
   const float2 lines = PristineGridLines(uv, float2(lineWidth, lineWidth));
   return lerp(lines.x, 1.0, lines.y);
}

// A checkerboard of unit squares: 0 on the squares whose integer coordinates add up to an even
// number, 1 on the others, and in between where a pixel covers both.
//
// The pixel's footprint is treated as a box of the width the derivatives give, and the pattern
// is averaged over it exactly (Inigo Quilez, "Filtering procedural textures"). Along one axis
// the checker is a square wave of +1 and -1. Its integral is a triangle wave, so its average
// over [u - w/2, u + w/2] is the difference of the triangle wave at the two ends, divided by w.
// The board is the product of the two axes' square waves, and averaging each axis separately
// treats the footprint as an axis-aligned box, which is close enough. Far away, where a pixel
// covers many squares, the average tends to 0.5: a flat tone, not moire.
float FilteredChecker(const float2 uv) {
   const float2 width = max(abs(ddx(uv)), abs(ddy(uv))) + 0.00001;
   const float2 wave = 2.0 * (abs(frac((uv - 0.5 * width) * 0.5) - 0.5) - abs(frac((uv + 0.5 * width) * 0.5) - 0.5)) / width;
   return 0.5 - 0.5 * wave.x * wave.y;
}

// What a material's grid pattern draws. Lengths are in the units of the position it is given.
struct GridPattern {
   // The color of the lines, which replaces the surface's color where they cover it.
   float3 lineColor;
   float3 floorColor;
   float3 wallColor;
   // The size of a cell, between neighbouring lines.
   float cellSize;
   // How many finer cells each cell is divided into, along each side.
   float subdivisions;
   // As fractions of a cell and of a finer cell.
   float lineWidth;
   float secondaryLineWidth;
   // How strongly the finer lines show, and how much darker the checkerboard's odd cells are:
   // 0 not at all, 1 fully.
   float secondaryStrength;
   float checkerStrength;
   // The power the normal's components are raised to before they weight the three projections:
   // higher gives sharper changes between them (see ApplyGridPattern).
   float blendSharpness;
};

// The surface's color with the grid pattern drawn over it: color is tinted by the floor or wall
// color and darkened on odd checker cells, and then covered by the lines.
//
// The pattern is 2D, and a surface can face any way, so it is projected along each of the three
// axes, onto the planes x = 0, y = 0 and z = 0, and the three results are blended by how
// directly the surface faces along each axis ("triplanar" mapping). A floor, facing along y, is
// drawn entirely with the pattern of the plane y = 0; a slope is a mix. The weights are the
// normal's components raised to blendSharpness, so that the mix is confined to surfaces near
// 45 degrees rather than smeared across all of them. Each projection also keeps a surface that
// lies along a grid line from being drawn as all line: a floor at y = 0 lies along a line of the
// x and z projections, but those carry no weight on it.
//
// floorColor and wallColor are blended by the weight of the y projection, so they follow the
// same transition. Ceilings count as floors.
float3 ApplyGridPattern(const GridPattern pattern, const float3 color, const float3 position, const float3 normal) {
   float3 weights = pow(abs(normal), pattern.blendSharpness);
   weights /= max(weights.x + weights.y + weights.z, 0.00001);

   const float3 cell = position / pattern.cellSize;
   // Each plane's two coordinates: the projection along x uses z and y, and so on.
   const float2 planes[3] = {cell.zy, cell.xz, cell.xy};
   float lines = 0.0;
   float secondaryLines = 0.0;
   float checker = 0.0;
   [unroll]
   for (uint axis = 0; axis < 3; ++axis) {
      lines += weights[axis] * PristineGrid(planes[axis], pattern.lineWidth);
      secondaryLines += weights[axis] * PristineGrid(planes[axis] * pattern.subdivisions, pattern.secondaryLineWidth);
      checker += weights[axis] * FilteredChecker(planes[axis]);
   }

   float3 result = color * lerp(pattern.wallColor, pattern.floorColor, weights.y);
   result *= 1.0 - pattern.checkerStrength * checker;
   result = lerp(result, pattern.lineColor, secondaryLines * pattern.secondaryStrength);
   return lerp(result, pattern.lineColor, lines);
}
