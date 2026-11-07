#pragma once

#include <cstdint>

namespace Pikzel {

// A comparison between a new value and a stored one, used in two places:
//
//  - The depth test (GraphicsPipelineSettings::depthCompareOp): a fragment passes (is drawn)
//    when "fragment depth <op> stored depth" holds.
//  - Comparison samplers (SamplerSettings::compareOp): sampling returns 1 where
//    "reference value <op> texel value" holds and 0 where it does not, which is how shaders
//    test a point against a shadow map.
enum class CompareOp : uint8_t {
   Never,
   Less,
   Equal,
   LessEqual,
   Greater,
   NotEqual,
   GreaterEqual,
   Always,
};

}
