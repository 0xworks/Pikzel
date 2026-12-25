#pragma once

#include "PikzelEd/EntityCommands.h"

#include <imgui.h>

namespace Pikzel {

// Draws a menu item for each entity command, in the menu being drawn, and returns the one chosen, or
// None. Those with nothing to act on, or that are refused, are greyed out, the refused ones with a
// tooltip saying why.
EntityCommand DrawEntityCommandItems(const EditorContext& context);

// Draws the menu item for command alone, and returns whether it was chosen.
bool DrawEntityCommandItem(const EditorContext& context, EntityCommand command);

// The entity command whose shortcut was pressed, or None: Ctrl+X, C, V and D, and Delete. routeFlags
// say who gets the keys (see ImGui::Shortcut): by default the current window, while it or anything
// in it has the focus. A text field being typed in has the first claim on them either way, so that
// deleting characters never deletes an entity, and copying them never copies one.
EntityCommand ReadEntityShortcuts(ImGuiInputFlags routeFlags = ImGuiInputFlags_None);

}
