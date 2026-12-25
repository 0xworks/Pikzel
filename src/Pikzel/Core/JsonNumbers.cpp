#include "Pikzel/Core/JsonNumbers.h"
#include "Pikzel/Core/Log.h"

#include <cmath>
#include <limits>

namespace Pikzel {

float
ToFinite(const float value, bool* isReplaced) {
   if (std::isfinite(value)) {
      return value;
   }
   if (isReplaced != nullptr) {
      *isReplaced = true;
   }
   return std::isnan(value) ? 0.0f : std::copysign(std::numeric_limits<float>::max(), value);
}


void
WarnReplacedNumbers(const std::string_view file, const std::span<const std::string> replaced) {
   for (const std::string& path : replaced) {
      PKZL_CORE_LOG_WARN("{}: '{}' is a number that cannot be saved, such as an infinite one, and is saved as the nearest that can", file, path);
   }
}

}
