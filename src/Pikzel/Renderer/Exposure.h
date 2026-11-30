#pragma once

#include <cmath>

// Camera exposure, in photographers' terms.
//
// Scene values are physical: a white wall in sunlight reflects about 30,000 candela per
// square metre, and one lit by a desk lamp perhaps 30. A display shows 0 to 1. Like a
// camera, the renderer needs an exposure that maps the scene's range onto the display's.
// The engine follows Lagarde and de Rousiers 2014 ("Moving Frostbite to Physically Based
// Rendering"):
//
//  - An exposure value at ISO 100, EV100, sums up a camera's aperture and shutter time.
//    Each step of 1 halves the light reaching the sensor. A sunny day is about EV100 15, a
//    lit room about 7.
//  - The luminance that just saturates the sensor, displayed as white, is
//    Lmax = 1.2 * 2^EV100 (from the ISO standard for saturation-based sensitivity), so
//    exposure = 1 / Lmax.
//  - A camera's incident light meter picks EV100 = log2(E * 100 / C) for illuminance E,
//    with calibration constant C = 250. A white diffuse surface under E (luminance E / pi)
//    then shows at (E / pi) / (1.2 * E * 100 / 250), about 0.66, comfortably below white.
//
// The renderer only needs the exposure. Choosing EV100 (from a light meter reading, or a fixed
// value) is up to the application, or to automatic exposure, which measures the rendered image
// (see AutoExposure.h).
namespace Pikzel {

// The scale from scene luminance (candela per square metre) to display values, before tone
// mapping, for a camera set to ev100.
inline float
ComputeExposure(const float ev100) {
   return 1.0f / (1.2f * std::exp2(ev100));
}

// The EV100 an incident light meter chooses for an illuminance in lux.
inline float
ComputeMeteredEv100(const float illuminance) {
   constexpr float meterCalibration = 250.0f;
   return std::log2(illuminance * 100.0f / meterCalibration);
}

}
