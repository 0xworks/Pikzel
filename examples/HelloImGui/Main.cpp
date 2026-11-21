// HelloImGui: the smallest program with a user interface built on PikzelImGui.
//
// It opens a window, creates a GPU device and swap chain as HelloTriangle does, and adds an
// ImGuiLayer, which owns the Dear ImGui context, feeds it input from the window, and draws its
// output with the engine's renderer. Each frame then has the same shape:
//
//    imGui.BeginFrame();
//    ... ImGui calls ...
//    imGui.Render(frame);
//
// The interface has two windows:
//
//  - Properties edits a plain struct, ShapeSettings, through its field descriptions (see
//    Pikzel/Core/Reflection.h). DrawField picks a widget for each field from its FieldType and
//    hints, so the struct needs no drawing code of its own. This is how the editor's properties
//    panel draws components, and how the graph editor will draw node properties.
//  - Canvas draws shapes from those settings with ImGui's draw list, so edits show at once.
//
// It runs on Vulkan by default. Pass --d3d12 to run on D3D12 instead (only available when
// the engine is built with PKZL_ENABLE_D3D12).

#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "PikzelImGui/FieldWidgets.h"
#include "PikzelImGui/ImGuiLayer.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;
// Sizes in logical pixels, scaled for the display: 20_lp is 30 pixels at 150%.
using pk::operator""_lp;

namespace {

enum class ShapeKind {
   Circle,
   Square,
   Triangle,
};

// Saved and shown by name. See FieldSettings::enumValues.
constexpr std::array<pk::EnumValue, 3> s_ShapeKindNames = {{
   {"Circle", static_cast<int64_t>(ShapeKind::Circle)},
   {"Square", static_cast<int64_t>(ShapeKind::Square)},
   {"Triangle", static_cast<int64_t>(ShapeKind::Triangle)},
}};

// An ordinary struct. Nothing in it knows about ImGui: its fields are described once, below,
// and the widgets come from the descriptions.
struct ShapeSettings {
   std::string Label = "Hello, ImGui";
   ShapeKind Kind = ShapeKind::Triangle;
   uint32_t Count = 6;
   float Size = 40.0f;
   float Spacing = 1.5f;
   float Rotation = 0.0f;                            // radians
   std::array<float, 3> Color = {0.8f, 0.2f, 0.05f}; // linear RGB
   bool IsFilled = true;
};


std::vector<pk::FieldDescription>
DescribeShapeSettings() {
   return {
      pk::MakeField<&ShapeSettings::Label>("label"),
      pk::MakeField<&ShapeSettings::Kind>("kind", {.enumValues = s_ShapeKindNames}),
      pk::MakeField<&ShapeSettings::Count>("count"),
      pk::MakeField<&ShapeSettings::Size>("size", {.min = 4.0f, .max = 200.0f, .speed = 0.5f, .unit = "px"}),
      pk::MakeField<&ShapeSettings::Spacing>("spacing", {.min = 0.5f, .max = 4.0f, .speed = 0.01f}),
      pk::MakeField<&ShapeSettings::Rotation>("rotation", {.hint = pk::FieldHint::Angle, .min = 0.0f, .max = 2.0f * std::numbers::pi_v<float>}),
      pk::MakeField<&ShapeSettings::Color>("color", {.hint = pk::FieldHint::Color}),
      pk::MakeField<&ShapeSettings::IsFilled>("isFilled", {.label = "Filled"}),
   };
}


// ImGui's colors are sRGB (the renderer converts them to linear for the sRGB back buffer), so
// a linear color is converted before it is given to the draw list.
ImU32
ToImGuiColor(const std::array<float, 3>& linear) {
   return ImGui::ColorConvertFloat4ToU32({pk::LinearToSrgb(linear[0]), pk::LinearToSrgb(linear[1]), pk::LinearToSrgb(linear[2]), 1.0f});
}


void
DrawShape(ImDrawList& drawList, const ImVec2 center, const ShapeSettings& settings) {
   const float radius = settings.Size * 0.5f * pk::GetUiScale();
   const ImU32 color = ToImGuiColor(settings.Color);
   const float thickness = 2.0_lp;

   if (settings.Kind == ShapeKind::Circle) {
      settings.IsFilled ? drawList.AddCircleFilled(center, radius, color) : drawList.AddCircle(center, radius, color, 0, thickness);
      return;
   }

   // A regular polygon, turned by the rotation. Squares start at a corner 45 degrees round, so
   // that a rotation of zero sits flat; triangles start pointing up.
   const int corners = settings.Kind == ShapeKind::Square ? 4 : 3;
   const float start = settings.Kind == ShapeKind::Square ? std::numbers::pi_v<float> * 0.25f : -std::numbers::pi_v<float> * 0.5f;
   std::array<ImVec2, 4> points = {};
   for (int i = 0; i < corners; ++i) {
      const float angle = start + settings.Rotation + 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(corners);
      points[static_cast<std::size_t>(i)] = {center.x + radius * std::cos(angle), center.y + radius * std::sin(angle)};
   }
   if (settings.IsFilled) {
      drawList.AddConvexPolyFilled(points.data(), corners, color);
   } else {
      drawList.AddPolyline(points.data(), corners, color, thickness, ImDrawFlags_Closed);
   }
}


class HelloImGui {
public:
   explicit HelloImGui(const pk::GraphicsApi api)
   : m_Window({.title = "Hello ImGui", .width = 1100, .height = 650})
   , m_Device({.api = api})
   , m_SwapChain(m_Device, m_Window)
   // No settings file: the window layout starts the same on every run.
   , m_ImGui(m_Window, m_Device, m_SwapChain, {})
   , m_Fields(DescribeShapeSettings()) {}

   ~HelloImGui() {
      // The GPU may still be drawing the last frames, which use the ImGui renderer's buffers.
      m_Device.WaitIdle();
   }

   HelloImGui(const HelloImGui&) = delete;
   HelloImGui& operator=(const HelloImGui&) = delete;

   void Run() {
      while (!m_Window.ShouldClose()) {
         PKZL_PROFILE_FRAME();
         pk::Window::PollEvents();
         if (m_Window.IsMinimized()) {
            pk::Window::WaitEvents();
            continue;
         }

         // The UI is built before a frame is acquired, and finished without drawing if there
         // is none (the swap chain is being recreated, for example), so ImGui always sees a
         // complete frame.
         m_ImGui.BeginFrame();
         DrawUI();

         auto frame = m_SwapChain.BeginFrame();
         if (!frame) {
            m_ImGui.EndFrame();
            continue;
         }
         m_ImGui.Render(*frame);
         m_SwapChain.EndFrame();
      }
   }

private:
   void DrawUI() {
      DrawProperties();
      DrawCanvas();
      if (m_IsDemoVisible) {
         ImGui::ShowDemoWindow(&m_IsDemoVisible);
      }
   }

   void DrawProperties() {
      ImGui::SetNextWindowPos(ImVec2(20_lp, 20_lp), ImGuiCond_FirstUseEver);
      ImGui::SetNextWindowSize(ImVec2(380_lp, 340_lp), ImGuiCond_FirstUseEver);
      if (ImGui::Begin("Properties")) {
         // One row per described field. DrawField edits the struct in place, through the
         // field's access function, and reports what changed (unused here: an editor records
         // undo steps from it).
         if (const pk::PropertyTable table("Shape"); table) {
            for (const pk::FieldDescription& field : m_Fields) {
               pk::DrawField(field, &m_Settings, m_RotationEditor);
            }
         }

         ImGui::Spacing();
         ImGui::Separator();
         // A hand-written row, with the same widgets the generated ones use.
         if (const pk::PropertyTable table("Options"); table) {
            pk::Widgets::Checkbox("Show ImGui Demo", m_IsDemoVisible);
         }
      }
      ImGui::End();
   }

   void DrawCanvas() {
      ImGui::SetNextWindowPos(ImVec2(420_lp, 20_lp), ImGuiCond_FirstUseEver);
      ImGui::SetNextWindowSize(ImVec2(640_lp, 580_lp), ImGuiCond_FirstUseEver);
      if (ImGui::Begin("Canvas")) {
         ImGui::TextUnformatted(m_Settings.Label.c_str());

         // The shapes are laid out in a row centred in the space left below the label.
         const ImVec2 origin = ImGui::GetCursorScreenPos();
         const ImVec2 available = ImGui::GetContentRegionAvail();
         const float step = m_Settings.Size * m_Settings.Spacing * pk::GetUiScale();
         const float rowWidth = step * static_cast<float>(m_Settings.Count > 0 ? m_Settings.Count - 1 : 0);
         const float y = origin.y + available.y * 0.5f;
         ImDrawList& drawList = *ImGui::GetWindowDrawList();
         drawList.PushClipRect(origin, ImVec2(origin.x + available.x, origin.y + available.y), true);
         for (uint32_t i = 0; i < m_Settings.Count; ++i) {
            const float x = origin.x + (available.x - rowWidth) * 0.5f + step * static_cast<float>(i);
            DrawShape(drawList, ImVec2(x, y), m_Settings);
         }
         drawList.PopClipRect();
      }
      ImGui::End();
   }

   pk::Window m_Window;
   pk::GraphicsDevice m_Device;
   pk::SwapChain m_SwapChain;
   pk::ImGuiLayer m_ImGui;

   ShapeSettings m_Settings;
   std::vector<pk::FieldDescription> m_Fields;
   // DrawField needs one for Quaternion fields. ShapeSettings has none, but the editor is cheap.
   pk::RotationEditor m_RotationEditor;
   bool m_IsDemoVisible = false;
};


pk::GraphicsApi
ParseGraphicsApi(const std::span<char*> arguments) {
   for (const std::string_view argument : arguments) {
      if (argument == "--d3d12") {
         return pk::GraphicsApi::D3D12;
      }
   }
   return pk::GraphicsApi::Vulkan;
}

}


int
main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      HelloImGui app(ParseGraphicsApi(std::span(argv, static_cast<std::size_t>(argc))));
      app.Run();
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
