#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "PikzelEd/EditorContext.h"

#include <imgui.h>

#include <cstdint>
#include <span>
#include <string>

namespace Pikzel {

class CommandList;

// The type of the drag and drop payload for an entity dragged from the hierarchy, which other
// panels may accept. The payload is the entity's Id, which, unlike its handle, cannot come to
// mean another entity while the drag is in progress.
inline constexpr const char* EntityPayloadType = "PKZL_ENTITY";

// A dockable editor window.
//
// Each panel is an ImGui window that it draws every frame, with a name, an icon (see Icons.h)
// and an open/closed state that the View menu toggles. Draw() does the parts every panel shares,
// and calls OnImGui for the contents.
//
// The window's title, shown on its tab and in the View menu, is the icon and the name. ImGui
// identifies a window by its title, unless the title holds "###", when only what follows is
// used, so the title ends in "###" and the name: the window keeps the same ID, and the same
// saved position, whatever the icon. Code that finds a panel's window by its title, such as
// ImGui::SetWindowFocus or ImGui::DockBuilderDockWindow, may use either the full title or
// "###" and the name.
class Panel {
public:
   // isPadded false removes the space between the window's edges and its contents, for
   // panels that fill themselves edge to edge, such as a viewport.
   Panel(std::string name, const char* icon, ImGuiWindowFlags windowFlags = ImGuiWindowFlags_None, bool isPadded = true);
   virtual ~Panel() = default;

   Panel(const Panel&) = delete;
   Panel& operator=(const Panel&) = delete;

   // Draws the panel's window, if it is open.
   void Draw(EditorContext& context);
   // Draws the panel's contents alone, into whatever window or child window the caller has begun,
   // for a panel embedded in another's window: the prefab editor shows its prefab with a
   // hierarchy, properties and viewport of its own (see PrefabEditorPanel). The panel's own
   // window, name and open state play no part.
   void DrawContents(EditorContext& context);

   // Records rendering whatever images the panel draws for itself, such as a preview. Called every
   // frame after the UI, whether or not the panel is open. Most panels have none.
   virtual void Render(CommandList& commandList, uint32_t inFlightIndex);
   // Forgets what the panel keeps of assets that a compile changed, so that it reads them again.
   // Called once the asset manager has forgotten its own copies (AssetManager::Invalidate). Most
   // panels keep nothing.
   virtual void InvalidateAssets(std::span<const AssetId> ids);

   const std::string& GetName() const;
   // The icon, the name and the window's ID (see above).
   const std::string& GetTitle() const;
   bool IsOpen() const;
   void SetOpen(bool isOpen);
   // Whether the panel's window, or anything in it, had the keyboard focus when it was last drawn.
   bool IsFocused() const;
   // Whether the panel is open in the default layout: when the editor first runs, and after
   // View > Reset Layout. Panels are, unless they call SetOpenByDefault(false).
   bool IsOpenByDefault() const;

protected:
   // For a panel's constructor: sets whether it is open by default, and opens or closes it
   // to match. The editor's saved settings may then reopen or close it.
   void SetOpenByDefault(bool isOpen);

   // Draws the window's contents. Called between ImGui::Begin and ImGui::End, only while the
   // window is visible.
   virtual void OnImGui(EditorContext& context) = 0;

private:
   std::string m_Name;
   std::string m_Title;
   ImGuiWindowFlags m_WindowFlags = ImGuiWindowFlags_None;
   bool m_IsPadded = true;
   bool m_IsOpen = true;
   bool m_IsFocused = false;
   bool m_IsOpenByDefault = true;
};

}
