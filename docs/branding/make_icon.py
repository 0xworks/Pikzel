"""Builds the editor's Windows icon, src/PikzelEd/Resources/PikzelEd.ico, from the SVGs here.

Run it again after changing the mark:

    python docs/branding/make_icon.py

Needs Pillow and NumPy (pip install pillow numpy).

Windows picks whichever image in an .ico is closest to the size it needs: 16 pixels for the
title bar at 100% scale, 32 for the taskbar, up to 256 for large icons in Explorer. Each size is
drawn here from the mark's geometry, rather than scaled down from the largest, so that each is
as sharp as it can be.

The mark is made only of straight-edged polygons, so a full SVG renderer is not needed. Each
pixel is sampled at 8 by 8 points, and its colour is the average of theirs, which anti-aliases
the edges (see draw).

At 16 pixels the isometric cube is too small to read, so favicon-16.svg is used instead: the
flat mark, already snapped to whole pixels, so that it comes out with hard edges.
"""

import pathlib
import xml.etree.ElementTree as ElementTree

import numpy
from PIL import Image, ImageColor

BRANDING_DIR = pathlib.Path(__file__).resolve().parent
OUTPUT_PATH = BRANDING_DIR.parent.parent / "src" / "PikzelEd" / "Resources" / "PikzelEd.ico"

SVG_NAMESPACE = "{http://www.w3.org/2000/svg}"
SUPERSAMPLING = 8
SIZES = [20, 24, 32, 40, 48, 64, 128, 256]


def read_shapes(svg_path):
    """Returns the SVG's viewBox and its shapes, as (points, colour) pairs in viewBox units.

    Only what the branding SVGs use is understood: polygons and rects with a fill colour.
    """
    root = ElementTree.parse(svg_path).getroot()
    view_box = [float(value) for value in root.get("viewBox").split()]
    shapes = []
    for element in root.iter():
        tag = element.tag.removeprefix(SVG_NAMESPACE)
        if tag == "polygon":
            values = [float(value) for value in element.get("points").replace(",", " ").split()]
            points = list(zip(values[0::2], values[1::2]))
        elif tag == "rect":
            x, y = float(element.get("x", 0)), float(element.get("y", 0))
            width, height = float(element.get("width")), float(element.get("height"))
            points = [(x, y), (x + width, y), (x + width, y + height), (x, y + height)]
        else:
            continue
        shapes.append((points, element.get("fill")))
    return view_box, shapes


def fill_mask(points, sample_x, sample_y):
    """Returns which samples are inside the polygon, by the even-odd rule.

    A ray from each sample to the right crosses the polygon's edges an odd number of times if
    the sample is inside. Each edge counts for samples from its lower end up to, but not
    including, its upper end, so a sample exactly on an edge two polygons share is inside one of
    them and not both: faces that share an edge leave no gap and no overlap between them.
    """
    inside = numpy.zeros(sample_x.shape, dtype=bool)
    for (x0, y0), (x1, y1) in zip(points, points[1:] + points[:1]):
        if y0 == y1:
            continue
        spans = (y0 <= sample_y) != (y1 <= sample_y)
        crossing_x = x0 + (sample_y - y0) * (x1 - x0) / (y1 - y0)
        inside ^= spans & (sample_x < crossing_x)
    return inside


def draw(view_box, shapes, size):
    """Draws the shapes onto a transparent square of size pixels, centring the viewBox in it."""
    min_x, min_y, width, height = view_box
    scale = size / max(width, height)
    offset_x = (size - width * scale) / 2 - min_x * scale
    offset_y = (size - height * scale) / 2 - min_y * scale

    # The centres of SUPERSAMPLING by SUPERSAMPLING samples in each pixel, in pixel units.
    samples = (numpy.arange(size * SUPERSAMPLING) + 0.5) / SUPERSAMPLING
    sample_x, sample_y = numpy.meshgrid(samples, samples)

    # Later shapes are painted over earlier ones, as in SVG.
    colours = numpy.zeros(sample_x.shape + (4,))
    for points, colour in shapes:
        screen_points = [(offset_x + x * scale, offset_y + y * scale) for x, y in points]
        colours[fill_mask(screen_points, sample_x, sample_y)] = (*ImageColor.getrgb(colour), 255)

    # Averages each pixel's samples. Colours are averaged weighted by alpha, so that the colour
    # of an edge pixel is that of the shape, not darkened by the transparent black around it.
    blocks = colours.reshape(size, SUPERSAMPLING, size, SUPERSAMPLING, 4)
    alpha = blocks[..., 3].mean(axis=(1, 3))
    rgb = (blocks[..., :3] * blocks[..., 3:]).mean(axis=(1, 3)) / numpy.maximum(alpha, 1.0)[..., None]
    pixels = numpy.dstack([rgb, alpha]).round().astype(numpy.uint8)
    return Image.fromarray(pixels, "RGBA")


def main():
    mark_view_box, mark_shapes = read_shapes(BRANDING_DIR / "logo.svg")
    small_view_box, small_shapes = read_shapes(BRANDING_DIR / "favicon-16.svg")

    images = [draw(small_view_box, small_shapes, 16)]
    images += [draw(mark_view_box, mark_shapes, size) for size in SIZES]

    OUTPUT_PATH.parent.mkdir(parents=True, exist_ok=True)
    largest = images[-1]
    largest.save(OUTPUT_PATH, format="ICO", sizes=[image.size for image in images], append_images=images[:-1])
    print(f"Wrote {OUTPUT_PATH}")


if __name__ == "__main__":
    main()
