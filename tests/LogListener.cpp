#include "Pikzel/Core/Log.h"

#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

namespace {

// Engine code logs through loggers that Log::Init() creates, so they must exist before any
// test runs.
class LogListener : public Catch::EventListenerBase {
public:
   using EventListenerBase::EventListenerBase;

   void testRunStarting(const Catch::TestRunInfo& /*testRunInfo*/) override {
      Pikzel::Log::Init();
   }

   void testRunEnded(const Catch::TestRunStats& /*testRunStats*/) override {
      Pikzel::Log::Shutdown();
   }
};

}

CATCH_REGISTER_LISTENER(LogListener)
