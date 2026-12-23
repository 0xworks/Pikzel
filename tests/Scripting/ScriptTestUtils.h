#pragma once

#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include <spdlog/sinks/ringbuffer_sink.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Collects the application logger's messages while it exists, formatted "level: message". Scripts
// log through the application logger, so this is how the scripting tests see what managed code
// did.
class LogCapture {
public:
   explicit LogCapture(const std::size_t capacity = 512)
   : m_Sink(std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(capacity))
   , m_Capacity(capacity) {
      m_Sink->set_pattern("%l: %v");
      Pikzel::Log::GetAppLogger().sinks().push_back(m_Sink);
   }

   ~LogCapture() {
      auto& sinks = Pikzel::Log::GetAppLogger().sinks();
      std::erase(sinks, m_Sink);
   }

   LogCapture(const LogCapture&) = delete;
   LogCapture& operator=(const LogCapture&) = delete;

   std::vector<std::string> GetMessages() const {
      return m_Sink->last_formatted();
   }

   // The messages that contain text, in order, without their level, and with nothing after the
   // first line (an exception's stack trace).
   std::vector<std::string> GetMessages(const std::string_view text) const {
      std::vector<std::string> matching;
      for (const std::string& message : GetMessages()) {
         if (message.find(text) == std::string::npos) {
            continue;
         }
         const std::size_t start = message.find(": ") + 2;
         const std::size_t end = message.find_first_of("\r\n", start);
         matching.push_back(message.substr(start, end == std::string::npos ? std::string::npos : end - start));
      }
      return matching;
   }

   bool Contains(const std::string_view text) const {
      const auto messages = GetMessages();
      return std::ranges::any_of(messages, [text](const std::string& message) {
         return message.find(text) != std::string::npos;
      });
   }

   // Forgets what has been captured so far.
   void Clear() {
      m_Sink->flush();
      const auto sinkIndex = std::ranges::find(Pikzel::Log::GetAppLogger().sinks(), m_Sink);
      if (sinkIndex != Pikzel::Log::GetAppLogger().sinks().end()) {
         *sinkIndex = m_Sink = std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(m_Capacity);
         m_Sink->set_pattern("%l: %v");
      }
   }

private:
   std::shared_ptr<spdlog::sinks::ringbuffer_sink_mt> m_Sink;
   std::size_t m_Capacity;
};


// The components the scripting tests' script systems run with: the engine's, registered as the
// editor registers them, which is what Pikzel.Managed's component wrappers were generated from.
inline const Pikzel::ComponentRegistry&
GetScriptTestComponents() {
   static const Pikzel::ComponentRegistry registry = [] {
      Pikzel::ComponentRegistry components;
      Pikzel::RegisterSceneComponents(components);
      Pikzel::RegisterPhysicsComponents(components);
      Pikzel::RegisterGameplayComponents(components);
      Pikzel::RegisterAiComponents(components);
      Pikzel::RegisterScriptComponents(components);
      return components;
   }();
   return registry;
}
