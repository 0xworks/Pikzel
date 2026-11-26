#pragma once

#include "PikzelEd/SnapshotHistory.h"

#include <string_view>

namespace Pikzel {

// The undo and redo controls the asset editors share, for their SnapshotHistory.
enum class HistoryAction {
   None,
   Undo,
   Redo,
};

// Two small arrow buttons, on the current line, greyed out when there is nothing to undo or redo,
// whose tooltips name the step ("Undo Remove Bone (Ctrl+Z)"). Returns which was clicked.
HistoryAction DrawHistoryButtons(bool canUndo, std::string_view undoDescription, bool canRedo, std::string_view redoDescription);

template<typename T>
HistoryAction
DrawHistoryButtons(const SnapshotHistory<T>& history) {
   return DrawHistoryButtons(history.CanUndo(), history.GetUndoDescription(), history.CanRedo(), history.GetRedoDescription());
}

// Ctrl+Z, and Ctrl+Y or Ctrl+Shift+Z, repeating while held, for the window being drawn. They are
// routed to the focused window, which wins over the editor's global shortcuts for the scene, so
// they undo the asset editor's edits while it has the focus and the scene's otherwise. A text
// field being typed in takes them for its own undo first.
HistoryAction ReadHistoryShortcuts();

}
