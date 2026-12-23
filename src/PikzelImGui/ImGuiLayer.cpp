#include "PikzelImGui/ImGuiLayer.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>
#include <imgui_impl_glfw.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// Scales one "Key=x,y" token, if its key is one of the layout's sizes or positions.
//
// Window positions are saved relative to the viewport they are in, so they scale like sizes.
// ViewportPos, the viewport's own position on the desktop, is left alone: it does not start
// with any of these keys, so it never matches.
std::string
ScaleToken(const std::string_view token, const float factor) {
   using namespace std::string_view_literals;
   static constexpr std::array keys = {"Pos="sv, "Size="sv, "SizeRef="sv};

   for (const std::string_view key : keys) {
      if (!token.starts_with(key)) {
         continue;
      }
      const char* const end = token.data() + token.size();
      int x = 0;
      int y = 0;
      const auto [comma, xError] = std::from_chars(token.data() + key.size(), end, x);
      if (xError != std::errc() || comma == end || *comma != ',') {
         break;
      }
      const auto [last, yError] = std::from_chars(comma + 1, end, y);
      if (yError != std::errc() || last != end) {
         break;
      }
      return std::format("{}{},{}", key, std::lround(static_cast<float>(x) * factor), std::lround(static_cast<float>(y) * factor));
   }
   return std::string(token);
}


// Multiplies the sizes and positions in ImGui's settings text by factor: the content scale to
// turn logical pixels into physical ones when loading, its reciprocal when saving.
//
// Only two sections hold layout sizes. [Window] sections have one "Key=x,y" per line; the
// [Docking] section has a line per dock node, with tokens separated by spaces. Splitting each
// line at spaces handles both. Other sections are copied unchanged: [Table] sections record
// the font size their column widths were saved at (RefScale), and ImGui rescales the widths
// itself when the font size differs.
//
// The file stores whole numbers, so a size can be a pixel out after a round trip; it does not
// drift further on later ones.
std::string
ScaleLayout(const std::string_view settings, const float factor) {
   std::string result;
   result.reserve(settings.size());

   std::istringstream lines{std::string(settings)};
   std::string line;
   bool isLayoutSection = false;
   while (std::getline(lines, line)) {
      if (line.starts_with('[')) {
         isLayoutSection = line.starts_with("[Window]") || line.starts_with("[Docking]");
         result += line;
      } else if (isLayoutSection) {
         size_t start = 0;
         while (start < line.size()) {
            if (line[start] == ' ') {
               result += ' ';
               ++start;
               continue;
            }
            const size_t end = std::min(line.find(' ', start), line.size());
            result += ScaleToken(std::string_view(line).substr(start, end - start), factor);
            start = end;
         }
      } else {
         result += line;
      }
      result += '\n';
   }
   return result;
}

}


ImGuiLayer::Context::Context() {
   IMGUI_CHECKVERSION();
   ImGui::CreateContext();
}


ImGuiLayer::Context::~Context() {
   ImGui::DestroyContext();
}


ImGuiLayer::PlatformBackend::PlatformBackend(Window& window) {
   // "Other" means a graphics API other than OpenGL, for which GLFW creates no context.
   if (!ImGui_ImplGlfw_InitForOther(window.GetGlfwWindow(), true)) {
      throw std::runtime_error("Failed to initialise Dear ImGui's GLFW backend");
   }
}


ImGuiLayer::PlatformBackend::~PlatformBackend() {
   ImGui_ImplGlfw_Shutdown();
}


ImGuiLayer::ImGuiLayer(Window& window, GraphicsDevice& device, const SwapChain& swapChain, std::filesystem::path settingsPath)
: m_Window(window)
, m_ContentScale(window.GetContentScale())
, m_LayoutScale(m_ContentScale)
, m_SettingsPath(std::move(settingsPath))
, m_PlatformBackend(window)
, m_Renderer(device, swapChain.GetFormat(), swapChain.GetFramesInFlight()) {
   ImGuiIO& io = ImGui::GetIO();
   // ImGui would read and write the settings file itself, in physical pixels. With no file
   // name it leaves that to the layer (see LoadSettings and SaveSettings), and only sets
   // io.WantSaveIniSettings when the settings have changed.
   io.IniFilename = nullptr;
   io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
   // Panels are moved by their tab or title bar only, so that dragging inside a panel (to
   // orbit the viewport camera, say) never moves the panel instead.
   io.ConfigWindowsMoveFromTitleBarOnly = true;

   Theme::LoadFonts();
   Theme::ApplyStyle(m_ContentScale);
}


ImGuiLayer::~ImGuiLayer() {
   SaveSettings();
}


void
ImGuiLayer::BeginFrame() {
   PKZL_PROFILE_FUNCTION();
   // Loaded here rather than in the constructor, so that a client can add settings handlers
   // of its own (ImGui::AddSettingsHandler) between constructing the layer and its first frame,
   // and have them read from the file too.
   if (!m_IsSettingsLoaded) {
      m_IsSettingsLoaded = true;
      LoadSettings();
   }

   // Between frames, so the layout being saved is a finished one.
   if (ImGui::GetIO().WantSaveIniSettings) {
      SaveSettings();
   }

   // The scale is checked every frame rather than through a GLFW callback: it is a cheap query,
   // and Window already owns the window's callback slot. The style must not change during a
   // frame, so this is the place for it. Fonts need no rebuild: ImGui rasterises glyphs at the
   // new size as they are needed.
   if (const float contentScale = m_Window.GetContentScale(); contentScale != m_ContentScale) {
      m_ContentScale = contentScale;
      Theme::ApplyStyle(contentScale);
   }

   ImGui_ImplGlfw_NewFrame();
   ImGui::NewFrame();
}


void
ImGuiLayer::Render(Frame& frame) {
   PKZL_PROFILE_FUNCTION();
   ImGui::Render();
   // Anywhere no panel covers shows the theme's darkest background.
   const ImVec4 background = Theme::Background0;
   m_Renderer.Render(*ImGui::GetDrawData(), frame.commandList, frame.backBuffer, frame.inFlightIndex, Color::FromSrgb(background.x, background.y, background.z));
}


void
ImGuiLayer::EndFrame() {
   ImGui::EndFrame();
}


const ImGuiRenderer&
ImGuiLayer::GetRenderer() const {
   return m_Renderer;
}


// Must run before the first ImGui::NewFrame: ImGui applies saved settings to windows and dock nodes as
// they are created.
void
ImGuiLayer::LoadSettings() {
   if (m_SettingsPath.empty() || !std::filesystem::exists(m_SettingsPath)) {
      return;
   }
   const std::vector<std::byte> file = Filesystem::ReadBinaryFile(m_SettingsPath);
   const std::string settings = ScaleLayout({reinterpret_cast<const char*>(file.data()), file.size()}, m_LayoutScale);
   ImGui::LoadIniSettingsFromMemory(settings.data(), settings.size());
}


void
ImGuiLayer::SaveSettings() {
   // Never loaded, so nothing was shown: saving now would replace the user's layout with
   // ImGui's empty one.
   if (m_SettingsPath.empty() || !m_IsSettingsLoaded) {
      ImGui::GetIO().WantSaveIniSettings = false;
      return;
   }
   const std::string settings = ScaleLayout(ImGui::SaveIniSettingsToMemory(), 1.0f / m_LayoutScale);
   ImGui::GetIO().WantSaveIniSettings = false;

   std::ofstream file(m_SettingsPath, std::ios::binary);
   file << settings;
   if (!file) {
      PKZL_LOG_WARN("Failed to save the editor layout to '{}'", Filesystem::ToUtf8(m_SettingsPath));
   }
}

}
