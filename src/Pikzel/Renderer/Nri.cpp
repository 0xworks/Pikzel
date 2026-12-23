#include "Pikzel/Renderer/Nri.h"
#include "Pikzel/Renderer/GraphicsDevice.h"

#include <format>
#include <limits>
#include <stdexcept>

namespace Pikzel {

std::string_view
ToString(const nri::Result result) {
   switch (result) {
      case nri::Result::NOT_READY:
         return "NOT_READY";
      case nri::Result::DEVICE_LOST:
         return "DEVICE_LOST";
      case nri::Result::OUT_OF_DATE:
         return "OUT_OF_DATE";
      case nri::Result::INVALID_SDK:
         return "INVALID_SDK";
      case nri::Result::SUCCESS:
         return "SUCCESS";
      case nri::Result::FAILURE:
         return "FAILURE";
      case nri::Result::INVALID_ARGUMENT:
         return "INVALID_ARGUMENT";
      case nri::Result::OUT_OF_MEMORY:
         return "OUT_OF_MEMORY";
      case nri::Result::UNSUPPORTED:
         return "UNSUPPORTED";
      default:
         return "UNKNOWN";
   }
}


void
CheckNri(const nri::Result result, const std::string_view operation) {
   if (result == nri::Result::DEVICE_LOST) {
      throw DeviceLostError(std::format("{} failed: {}", operation, ToString(result)));
   }
   if (result != nri::Result::SUCCESS) {
      throw std::runtime_error(std::format("{} failed: {}", operation, ToString(result)));
   }
}


nri::Dim_t
ToNriDim(const uint32_t value) {
   if (value > std::numeric_limits<nri::Dim_t>::max()) {
      throw std::runtime_error(std::format("Texture dimension {} is too large (the maximum is {})", value, std::numeric_limits<nri::Dim_t>::max()));
   }
   return static_cast<nri::Dim_t>(value);
}


// The engine's Format enum is a small subset of NRI's. The two conversion functions are
// kept side by side so that adding a format means updating both together.
nri::Format
ToNri(const Format format) {
   switch (format) {
      case Format::R32Float:
         return nri::Format::R32_SFLOAT;
      case Format::RG32Float:
         return nri::Format::RG32_SFLOAT;
      case Format::RGB32Float:
         return nri::Format::RGB32_SFLOAT;
      case Format::RGBA32Float:
         return nri::Format::RGBA32_SFLOAT;
      case Format::RGBA8Unorm:
         return nri::Format::RGBA8_UNORM;
      case Format::RGBA8Srgb:
         return nri::Format::RGBA8_SRGB;
      case Format::BGRA8Unorm:
         return nri::Format::BGRA8_UNORM;
      case Format::BGRA8Srgb:
         return nri::Format::BGRA8_SRGB;
      case Format::RGB10A2Unorm:
         return nri::Format::R10_G10_B10_A2_UNORM;
      case Format::RGBA16Float:
         return nri::Format::RGBA16_SFLOAT;
      case Format::R8Unorm:
         return nri::Format::R8_UNORM;
      case Format::R32Uint:
         return nri::Format::R32_UINT;
      case Format::D32Float:
         return nri::Format::D32_SFLOAT;
      case Format::BC1Unorm:
         return nri::Format::BC1_RGBA_UNORM;
      case Format::BC1Srgb:
         return nri::Format::BC1_RGBA_SRGB;
      case Format::BC3Unorm:
         return nri::Format::BC3_RGBA_UNORM;
      case Format::BC3Srgb:
         return nri::Format::BC3_RGBA_SRGB;
      case Format::BC4Unorm:
         return nri::Format::BC4_R_UNORM;
      case Format::BC5Unorm:
         return nri::Format::BC5_RG_UNORM;
      case Format::BC7Unorm:
         return nri::Format::BC7_RGBA_UNORM;
      case Format::BC7Srgb:
         return nri::Format::BC7_RGBA_SRGB;
      case Format::Unknown:
      default:
         return nri::Format::UNKNOWN;
   }
}


Format
FromNri(const nri::Format format) {
   switch (format) {
      case nri::Format::R32_SFLOAT:
         return Format::R32Float;
      case nri::Format::RG32_SFLOAT:
         return Format::RG32Float;
      case nri::Format::RGB32_SFLOAT:
         return Format::RGB32Float;
      case nri::Format::RGBA32_SFLOAT:
         return Format::RGBA32Float;
      case nri::Format::RGBA8_UNORM:
         return Format::RGBA8Unorm;
      case nri::Format::RGBA8_SRGB:
         return Format::RGBA8Srgb;
      case nri::Format::BGRA8_UNORM:
         return Format::BGRA8Unorm;
      case nri::Format::BGRA8_SRGB:
         return Format::BGRA8Srgb;
      case nri::Format::R10_G10_B10_A2_UNORM:
         return Format::RGB10A2Unorm;
      case nri::Format::RGBA16_SFLOAT:
         return Format::RGBA16Float;
      case nri::Format::R8_UNORM:
         return Format::R8Unorm;
      case nri::Format::R32_UINT:
         return Format::R32Uint;
      case nri::Format::D32_SFLOAT:
         return Format::D32Float;
      case nri::Format::BC1_RGBA_UNORM:
         return Format::BC1Unorm;
      case nri::Format::BC1_RGBA_SRGB:
         return Format::BC1Srgb;
      case nri::Format::BC3_RGBA_UNORM:
         return Format::BC3Unorm;
      case nri::Format::BC3_RGBA_SRGB:
         return Format::BC3Srgb;
      case nri::Format::BC4_R_UNORM:
         return Format::BC4Unorm;
      case nri::Format::BC5_RG_UNORM:
         return Format::BC5Unorm;
      case nri::Format::BC7_RGBA_UNORM:
         return Format::BC7Unorm;
      case nri::Format::BC7_RGBA_SRGB:
         return Format::BC7Srgb;
      default:
         return Format::Unknown;
   }
}


nri::CompareOp
ToNri(const CompareOp compareOp) {
   switch (compareOp) {
      case CompareOp::Never:
         return nri::CompareOp::NEVER;
      case CompareOp::Less:
         return nri::CompareOp::LESS;
      case CompareOp::Equal:
         return nri::CompareOp::EQUAL;
      case CompareOp::LessEqual:
         return nri::CompareOp::LESS_EQUAL;
      case CompareOp::Greater:
         return nri::CompareOp::GREATER;
      case CompareOp::NotEqual:
         return nri::CompareOp::NOT_EQUAL;
      case CompareOp::GreaterEqual:
         return nri::CompareOp::GREATER_EQUAL;
      case CompareOp::Always:
      default:
         return nri::CompareOp::ALWAYS;
   }
}

}
