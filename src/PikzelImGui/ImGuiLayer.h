#pragma once

#include "PikzelImGui/ImGuiRenderer.h"

#include <filesystem>

namespace Pikzel {

class GraphicsDevice;
class SwapChain;
class Window;
struct Frame;

// Dear ImGui, set up for the engine's tools (the editor, and examples with a user interface):
// the ImGui context, the GLFW platform backend that feeds it input, and the renderer backend
// that draws its output.
//
// Each frame:
//
//    imGui.BeginFrame();
//    ... ImGui calls that build the UI ...
//    imGui.Render(frame);   // or EndFrame() if the swap chain gave no frame
//
// ImGui keeps its state in a global "current context". A program has at most one layer at a
// time, the context is created and destroyed with it, and nothing else creates contexts, so
// the global is harmless here. Like the window, it belongs to the main thread.
//
// The window must outlive the layer: the platform backend installs GLFW callbacks on it
// (chaining to the ones the Window already installed), and removes them on destruction.
//
// The layer also loads and saves ImGui's settings (the window layout: where panels are
// docked, how big they are) in the file it is given, if any. The editor keeps
// them in PikzelEd.ini next to the executable; the project launcher, whose layout is fixed,
// keeps none, so it cannot overwrite the editor's. ImGui writes sizes and positions in
// physical pixels; the layer converts them to logical pixels in the file, so a layout saved at
// one display scale comes back in the same proportions at another.
//
// ImGui saves only what it knows about. A client with state of its own to keep in the same
// file adds an ImGuiSettingsHandler before the first frame, which is when the file is read. The
// handler's data must outlive the layer, which saves the file once more when it is destroyed.
class ImGuiLayer {
public:
   // settingsPath is where ImGui's settings are loaded from and saved to. Empty for none.
   ImGuiLayer(Window& window, GraphicsDevice& device, const SwapChain& swapChain, std::filesystem::path settingsPath);
   ~ImGuiLayer();

   ImGuiLayer(const ImGuiLayer&) = delete;
   ImGuiLayer& operator=(const ImGuiLayer&) = delete;
   ImGuiLayer(ImGuiLayer&&) = delete;
   ImGuiLayer& operator=(ImGuiLayer&&) = delete;

   // Starts an ImGui frame. If the window's content scale has changed since the last frame
   // (it moved to a monitor with a different scale, or the user changed the setting), the
   // style is rebuilt for the new scale first.
   void BeginFrame();

   // Finishes the UI, and records drawing it into the frame's back buffer, which it clears
   // first.
   void Render(Frame& frame);

   // Finishes the UI without drawing it, for frames with nothing to draw into.
   void EndFrame();

   const ImGuiRenderer& GetRenderer() const;

private:
   // Creates the ImGui context in its constructor and destroys it in its destructor, so that
   // the context exists before, and outlives, the backends declared after it.
   struct Context {
      Context();
      ~Context();
      Context(const Context&) = delete;
      Context& operator=(const Context&) = delete;
   };

   struct PlatformBackend {
      explicit PlatformBackend(Window& window);
      ~PlatformBackend();
      PlatformBackend(const PlatformBackend&) = delete;
      PlatformBackend& operator=(const PlatformBackend&) = delete;
   };

   void LoadSettings();
   void SaveSettings();

   Window& m_Window;
   // The content scale the style was last built for. See BeginFrame.
   float m_ContentScale = 1.0f;
   // The content scale the layout was loaded at. ImGui does not resize panels when the scale
   // changes while the editor runs, so the layout stays in this scale's pixels, and is saved
   // with it.
   float m_LayoutScale = 1.0f;

   std::filesystem::path m_SettingsPath;
   // Settings are loaded at the start of the first frame (see BeginFrame).
   bool m_IsSettingsLoaded = false;
   Context m_Context;
   PlatformBackend m_PlatformBackend;
   ImGuiRenderer m_Renderer;
};

}
