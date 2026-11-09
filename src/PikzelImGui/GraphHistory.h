#pragma once

#include "Pikzel/Graph/Graph.h"

#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <string_view>

namespace Pikzel {

// The undo and redo history of one graph document.
//
// Each step is a copy of the whole graph as it was after the edit, as the scene editor's
// UndoHistory keeps snapshots rather than commands (see its header for that choice). A graph is
// a value type, so a snapshot is just a copy, and undoing is handing back the previous copy.
// That keeps one mechanism for every kind of edit, from dragging a value to deleting a node with
// its child graphs, at the cost of memory: one copy of the graph per step. Graphs written by
// hand are small, so that is cheap; snapshotting only the changed nodes would be the next step
// if one proves too large.
//
// Unlike UndoHistory, which records a before and an after per step, this keeps one state per
// step, with the graph as it was opened as the first. The state before a step is the previous
// step's, so nothing needs capturing before an edit begins: a host draws the graph editor, which
// changes the graph in place, and records the graph when the editor says an edit has finished.
//
// It also knows which state was last saved, so a host can tell whether its document has
// unsaved changes, including after undoing back to the saved state.
class GraphHistory {
public:
   // Starts the history with the graph as it was opened, which counts as saved.
   explicit GraphHistory(const Graph& graph);

   // Adds the graph after an edit as the newest step, discarding any steps that had been undone.
   // The oldest steps are dropped once there are more than s_MaxSteps.
   void Record(std::string description, const Graph& graph);

   bool CanUndo() const;
   bool CanRedo() const;

   // The descriptions of the steps Undo and Redo would apply ("Add Multiply"). Empty if none.
   std::string_view GetUndoDescription() const;
   std::string_view GetRedoDescription() const;

   // Steps back or forward, returning the graph to replace the document's with.
   const Graph& Undo();
   const Graph& Redo();

   // Notes that the current state has been saved.
   void MarkSaved();
   // Whether the current state is the one last saved.
   bool IsSaved() const;

private:
   static constexpr std::size_t s_MaxSteps = 256;

   struct Step {
      std::string description;
      Graph graph;
   };

   // m_Steps[m_Current] is the graph's current state. Steps after it have been undone.
   std::deque<Step> m_Steps;
   std::size_t m_Current = 0;
   // The index of the saved state, or none if it was discarded, by recording after undoing past
   // it or by dropping the oldest steps.
   std::optional<std::size_t> m_Saved = 0;
};

}
