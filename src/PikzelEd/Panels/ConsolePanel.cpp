#include "PikzelEd/Panels/ConsolePanel.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

#include <spdlog/sinks/base_sink.h>

#include <algorithm>
#include <cstddef>
#include <deque>
#include <charconv>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace Pikzel {

namespace {

// The place in a source file a message starts with, if it starts with one, in the form compilers
// use for errors: an absolute path, then the line, and optionally the column, in parentheses, and
// a colon:
//    X:\Game\Scripts\Spinner.cs(12,7): error CS1002: ; expected
// The path must be absolute, so that a message which merely has a number in parentheses near its
// start is not taken for one. The path may itself contain parentheses ("Program Files (x86)"), so
// the location is the first "(digits[,digits]):" in the message.
std::optional<SourceLocation>
ParseSourceLocation(const std::string_view text) {
   for (size_t open = text.find('('); open != std::string_view::npos; open = text.find('(', open + 1)) {
      const size_t close = text.find("):", open);
      if (close == std::string_view::npos) {
         return std::nullopt;
      }
      const std::string_view numbers = text.substr(open + 1, close - open - 1);
      uint32_t line = 0;
      uint32_t column = 0;
      const auto [lineEnd, lineError] = std::from_chars(numbers.data(), numbers.data() + numbers.size(), line);
      if (lineError != std::errc() || line == 0) {
         continue;
      }
      if (lineEnd != numbers.data() + numbers.size()) {
         if (*lineEnd != ',') {
            continue;
         }
         const auto [columnEnd, columnError] = std::from_chars(lineEnd + 1, numbers.data() + numbers.size(), column);
         if (columnError != std::errc() || columnEnd != numbers.data() + numbers.size()) {
            continue;
         }
      }
      const std::filesystem::path file = Filesystem::FromUtf8(text.substr(0, open));
      if (!file.is_absolute()) {
         return std::nullopt;
      }
      return SourceLocation{.file = file, .line = line, .column = column};
   }
   return std::nullopt;
}

}


// Keeps the most recent log messages, formatted, for the panel to draw.
//
// spdlog's base_sink locks its mutex around sink_it_, so messages arrive one at a time. The
// panel takes the same lock (Lock()) while it reads them.
class ConsolePanel::Sink final : public spdlog::sinks::base_sink<std::mutex> {
public:
   struct Message {
      spdlog::level::level_enum level = spdlog::level::info;
      std::string text;
      // Where the message points, if it starts with a place in a source file.
      std::optional<SourceLocation> location;
   };

   // Older messages are dropped beyond this, so a long session cannot use unbounded memory.
   static constexpr std::size_t MaxMessages = 10'000;

   [[nodiscard]] std::unique_lock<std::mutex> Lock() {
      return std::unique_lock(mutex_);
   }

   // Only while holding Lock().
   const std::deque<Message>& GetMessages() const {
      return m_Messages;
   }

   void Clear() {
      const std::lock_guard lock(mutex_);
      m_Messages.clear();
   }

protected:
   void sink_it_(const spdlog::details::log_msg& message) override {
      spdlog::memory_buf_t formatted;
      formatter_->format(message, formatted);

      std::string text(formatted.data(), formatted.size());
      // The formatter ends each message with a line break, which the panel does not need.
      while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
         text.pop_back();
      }

      const std::string_view payload(message.payload.data(), message.payload.size());
      m_Messages.push_back({message.level, std::move(text), ParseSourceLocation(payload)});
      if (m_Messages.size() > MaxMessages) {
         m_Messages.pop_front();
      }
   }

   void flush_() override {}

private:
   std::deque<Message> m_Messages;
};


namespace {

ImVec4
GetLevelColor(const spdlog::level::level_enum level) {
   switch (level) {
      case spdlog::level::trace:
      case spdlog::level::debug:
         return Theme::TextMuted;
      case spdlog::level::warn:
         return Theme::Warning;
      case spdlog::level::err:
      case spdlog::level::critical:
         return Theme::Error;
      default:
         return Theme::ConsoleText;
   }
}

}


// Changing a logger's sinks is not thread safe, so the panel is created and destroyed on the
// main thread while nothing else is logging, as the editor's panels are.
ConsolePanel::ConsolePanel(OpenCallback onOpen)
: Panel("Console", PKZL_ICON_TERMINAL_WINDOW)
, m_Sink(std::make_shared<Sink>())
, m_OnOpen(std::move(onOpen)) {
   // The level is shown by color, and every message here is from the app logger, so neither
   // needs to be in the text.
   m_Sink->set_pattern("[%T] %v");
   Log::GetAppLogger().sinks().push_back(m_Sink);
}


ConsolePanel::~ConsolePanel() {
   std::erase(Log::GetAppLogger().sinks(), m_Sink);
}


void
ConsolePanel::OnImGui(EditorContext& /*context*/) {
   if (ImGui::Button(PKZL_ICON_BROOM " Clear")) {
      m_Sink->Clear();
   }
   ImGui::Separator();

   if (!ImGui::BeginChild("##Messages", {0.0f, 0.0f}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
      ImGui::EndChild();
      return;
   }

   {
      const auto lock = m_Sink->Lock();
      const std::deque<Sink::Message>& messages = m_Sink->GetMessages();

      // A monospaced font keeps columns of numbers and paths in messages lined up.
      const ScopedFont font(Theme::GetMonoFont());

      // The clipper works out which messages are inside the visible area, so only those are
      // drawn, however many there are.
      ImGuiListClipper clipper;
      clipper.Begin(static_cast<int>(messages.size()));
      while (clipper.Step()) {
         for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const Sink::Message& message = messages[static_cast<std::size_t>(i)];
            {
               const ScopedColor color(ImGuiCol_Text, GetLevelColor(message.level));
               ImGui::TextUnformatted(message.text.c_str(), message.text.c_str() + message.text.size());
            }
            if (message.location && ImGui::IsItemHovered()) {
               // Underlined, with a hand cursor, as a link would be.
               const ImVec2 min = ImGui::GetItemRectMin();
               const ImVec2 max = ImGui::GetItemRectMax();
               ImGui::GetWindowDrawList()->AddLine({min.x, max.y}, {max.x, max.y}, ImGui::GetColorU32(GetLevelColor(message.level)));
               ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
               ImGui::SetTooltip("Click to open in the code editor");
               if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                  m_OnOpen(*message.location);
               }
            }
         }
      }
   }

   // Follow new messages while scrolled to the bottom: scrolling up to read stops following,
   // and scrolling back to the bottom resumes it. GetScrollMaxY() is from the last frame's
   // contents, so at the bottom it is still equal to the scroll position, and the scroll then
   // moves on to include this frame's new messages.
   if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
      ImGui::SetScrollHereY(1.0f);
   }

   ImGui::EndChild();
}

}
