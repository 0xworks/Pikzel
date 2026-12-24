#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Log.h"

#include <catch2/catch_test_macros.hpp>
#include <spdlog/sinks/ostream_sink.h>

#include <format>
#include <memory>
#include <source_location>
#include <sstream>
#include <string>
#include <vector>

namespace pk = Pikzel;

// A failing assertion stops the program, so these test what is reported rather than the stop.

namespace {

// Collects what is logged through logger while it exists.
class LogRecorder {
public:
   explicit LogRecorder(spdlog::logger& logger)
   : m_Logger(logger)
   , m_Sink(std::make_shared<spdlog::sinks::ostream_sink_mt>(m_Text)) {
      m_Sink->set_pattern("[%l] %v");
      m_Logger.sinks().push_back(m_Sink);
   }

   ~LogRecorder() {
      std::erase(m_Logger.sinks(), m_Sink);
   }

   std::string GetText() const {
      return m_Text.str();
   }

private:
   spdlog::logger& m_Logger;
   std::ostringstream m_Text;
   spdlog::sink_ptr m_Sink;
};

}


TEST_CASE("An assertion that holds evaluates its condition at most once, and not its message", "[core][assert]") {
   int conditionCount = 0;
   int messageCount = 0;
   PKZL_CORE_ASSERT(++conditionCount > 0, "Message {}", ++messageCount);
#ifdef NDEBUG
   CHECK(conditionCount == 0);
#else
   CHECK(conditionCount == 1);
#endif
   CHECK(messageCount == 0);
}


TEST_CASE("An assertion is a single statement", "[core][assert]") {
   bool isElseTaken = false;
   const bool isTrue = !isElseTaken;
   if (!isTrue)
      PKZL_ASSERT(isTrue);
   else
      isElseTaken = true;
   CHECK(isElseTaken);
}


TEST_CASE("A failed assertion is logged with its condition, message and place", "[core][assert]") {
   const std::source_location location = std::source_location::current();

   SECTION("with a message, by the engine") {
      const LogRecorder recorder(pk::Log::GetCoreLogger());
      pk::Detail::ReportAssertFailure(pk::Detail::AssertSource::Core, "index < count", pk::Detail::FormatAssertMessage("There is no slot {}", 7), location);
      CHECK(recorder.GetText().starts_with("[critical] Assertion failed: index < count: There is no slot 7 at "));
      CHECK(recorder.GetText().contains(std::format("AssertTests.cpp:{}", location.line())));
   }
   SECTION("without a message, by code built on the engine") {
      const LogRecorder recorder(pk::Log::GetAppLogger());
      pk::Detail::ReportAssertFailure(pk::Detail::AssertSource::App, "index < count", pk::Detail::FormatAssertMessage(), location);
      CHECK(recorder.GetText().starts_with("[critical] Assertion failed: index < count at "));
   }
   SECTION("at once, even where messages are being captured") {
      const LogRecorder recorder(pk::Log::GetCoreLogger());
      pk::Log::Capture capture;
      pk::Detail::ReportAssertFailure(pk::Detail::AssertSource::Core, "false", {}, location);
      CHECK(capture.Take().empty());
      CHECK_FALSE(recorder.GetText().empty());
   }
}
