#include "PikzelEd/EntityCommandControls.h"
#include "PikzelImGui/Icons.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace Pikzel {

namespace {

struct EntityCommandItem {
   EntityCommand command = EntityCommand::None;
   const char* label = nullptr;
   const char* shortcut = nullptr;
   ImGuiKeyChord keys = ImGuiKey_None;
};

constexpr std::array s_Items = {
   EntityCommandItem{EntityCommand::Cut, PKZL_ICON_SCISSORS " Cut", "Ctrl+X", ImGuiMod_Ctrl | ImGuiKey_X},
   EntityCommandItem{EntityCommand::Copy, PKZL_ICON_COPY " Copy", "Ctrl+C", ImGuiMod_Ctrl | ImGuiKey_C},
   EntityCommandItem{EntityCommand::Paste, PKZL_ICON_CLIPBOARD_TEXT " Paste", "Ctrl+V", ImGuiMod_Ctrl | ImGuiKey_V},
   EntityCommandItem{EntityCommand::Duplicate, PKZL_ICON_COPY_SIMPLE " Duplicate", "Ctrl+D", ImGuiMod_Ctrl | ImGuiKey_D},
   EntityCommandItem{EntityCommand::Delete, PKZL_ICON_TRASH " Delete", "Del", ImGuiKey_Delete},
};


bool
DrawItem(const EditorContext& context, const EntityCommandItem& item) {
   const std::string refusal(GetEntityCommandRefusal(context, item.command));
   const bool isChosen = ImGui::MenuItem(item.label, item.shortcut, false, refusal.empty() && HasEntityCommandTarget(context, item.command));
   if (!refusal.empty()) {
      ImGui::SetItemTooltip("%s", refusal.c_str());
   }
   return isChosen;
}

}


EntityCommand
DrawEntityCommandItems(const EditorContext& context) {
   EntityCommand chosen = EntityCommand::None;
   for (const EntityCommandItem& item : s_Items) {
      if (DrawItem(context, item)) {
         chosen = item.command;
      }
   }
   return chosen;
}


bool
DrawEntityCommandItem(const EditorContext& context, const EntityCommand command) {
   const auto item = std::ranges::find(s_Items, command, &EntityCommandItem::command);
   return item != s_Items.end() && DrawItem(context, *item);
}


// Every shortcut is asked about every time, rather than stopping at the first pressed: asking is also
// what claims the keys, and a key left unclaimed for a frame would go to another document.
EntityCommand
ReadEntityShortcuts(const ImGuiInputFlags routeFlags) {
   EntityCommand pressed = EntityCommand::None;
   for (const EntityCommandItem& item : s_Items) {
      if (ImGui::Shortcut(item.keys, routeFlags)) {
         pressed = item.command;
      }
   }
   return pressed;
}

}
