#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Log.h"

#include <format>
#include <iostream>
#include <string>

namespace Pikzel::Detail {

void
ReportAssertFailure(const AssertSource source, const std::string_view condition, const std::string_view message, const std::source_location& location) {
   const std::string text = std::format("Assertion failed: {}{}{} at {}:{}", condition, message.empty() ? "" : ": ", message, location.file_name(), location.line());
   // The loggers' own getters assert that they exist, so asking them without checking would fail
   // again, without end.
   if (!Log::IsInitialised()) {
      std::cerr << text << std::endl;
   } else if (source == AssertSource::Core) {
      PKZL_CORE_LOG_FATAL("{}", text);
   } else {
      PKZL_LOG_FATAL("{}", text);
   }
}

}
