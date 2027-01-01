# Pikzel branding

The Pikzel mark is an isometric cube with a vertical stem to its left. Together, the stem and cube form a "P".

| File | Use |
|---|---|
| `logo.svg` | Primary mark, for light and dark backgrounds |
| `logo-mono.svg` | Single colour (`currentColor`); faces separated by opacity |
| `logo-2d.svg` | Flat companion mark: line and box |
| `wordmark.svg` | Mark plus "ikzel" lettering, dark text, for light backgrounds |
| `wordmark-inverse.svg` | The same with light text, for dark backgrounds |
| `favicon-16.svg` | 16px favicon, pixel-snapped 2D mark |
| `favicon-32.svg` | 32px favicon: the primary mark centred on a square canvas |
| `make_icon.py` | Builds the editor's Windows icon, `src/PikzelEd/Resources/PikzelEd.ico`, from these SVGs |

The editor also draws the mark and wordmark itself, from the same geometry (`src/PikzelImGui/Branding.cpp`), and so does the player's loading screen (`src/PikzelPlayer/LoadingScreen.cpp`), which draws the mark only. A change to the mark's shape or colours goes in both, and in `Theme.h` too, and the icon is rebuilt with `python docs/branding/make_icon.py`.

## Licence

The engine's MIT License covers its code, but not the Pikzel name and logo: you are welcome to show them to say that something is made with Pikzel, as the player's loading screen does, and to leave them in copies and forks of the engine, but please don't use them as the name or logo of something else.

## Geometry

Units are those of the SVG viewBox (`0 0 102 150`).

- The cube is 80 wide. Its top face is 46 tall and each side face is 52 tall. Isometric edges use a slope of 23/40, which is close to tan 30°.
- The stem is 14 wide and sits 8 to the left of the cube.
- The stem lies in the plane of the cube's left face. Its top and bottom are cut at the same slope as that face's edges, and its top cut lines up with the top edge of the left face.
- The stem's tail drops 52 below the cube, about half the cube's height.

At 32px and above the primary mark is used as is. At 16px the 2D mark, snapped to whole pixels, reads more clearly than the isometric cube.

## Wordmark

The mark is the "p" of the wordmark: the cube is the bowl and the stem's tail is the descender. The remaining letters, "ikzel", are custom lettering rather than a font, built from the same parts as the mark:

- Strokes are 14 wide, the same as the stem, and the gaps between letters are also 14.
- The tops of the i, k and l are cut at the stem's isometric slope.
- The dot on the i is a small copy of the cube.
- The x-height runs from 6 to 94 (the cube spans 0 to 98). The cube's pointed top and bottom make it look smaller than a flat-topped letter of the same height.

Only the text colour changes between light and dark backgrounds. The mark keeps the shared palette. Use the wordmark at 32px tall or larger; below that, use the mark alone.

## Colours

One palette serves both light and dark backgrounds. The faces stay in the middle of the indigo range: the top face is dark enough to show against white, and the darkest face is light enough to show against near-black.

| Role | Colour |
|---|---|
| Stem | `#F97066` |
| Cube top | `#A5B4FC` |
| Cube left, 2D box | `#6366F1` |
| Cube right | `#4F46E5` |
| Wordmark text | `#1F2937` on light, `#F3F4F6` on dark |
