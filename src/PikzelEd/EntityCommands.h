#pragma once

#include <string>
#include <string_view>

namespace Pikzel {

struct EditorContext;

// What the user can do to the selected entities, or with those copied, from a menu or with a shortcut. The scene and the
// prefab editor offer the same commands, from the Edit menu, the hierarchy's menu and the keyboard,
// so what each does, and when it is refused, is decided here once. Drawing the menu items and
// reading the shortcuts needs ImGui, and is in EntityCommandControls.h.
enum class EntityCommand {
   None,
   Cut,
   Copy,
   Paste,
   Duplicate,
   Delete,
};

// Whether there is anything for command to act on: something copied for Paste, something selected for
// the rest. A command with nothing to act on is greyed out
// in menus, and its shortcut does nothing.
bool HasEntityCommandTarget(const EditorContext& context, EntityCommand command);

// Why command cannot be done to what it would act on, for telling the user. Empty if it can be, or if
// there is nothing to act on.
std::string_view GetEntityCommandRefusal(const EditorContext& context, EntityCommand command);

// Carries out command as one undo step (Copy changes nothing, so it makes none). Returns something
// the user should be told, for a toast: why it was refused, when nothing was changed, or that what
// was pasted refers to entities the scene does not have. Empty if there is nothing to tell. Must not
// be called while the scene is being iterated (see EntityEdits.h).
std::string RunEntityCommand(EditorContext& context, EntityCommand command);

}
