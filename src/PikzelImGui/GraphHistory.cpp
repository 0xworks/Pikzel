#include "PikzelImGui/GraphHistory.h"
#include "Pikzel/Core/Assert.h"

#include <utility>

namespace Pikzel {

GraphHistory::GraphHistory(const Graph& graph) {
   m_Steps.push_back({.description = {}, .graph = graph});
}


void
GraphHistory::Record(std::string description, const Graph& graph) {
   m_Steps.erase(m_Steps.begin() + static_cast<std::ptrdiff_t>(m_Current) + 1, m_Steps.end());
   if (m_Saved && *m_Saved > m_Current) {
      m_Saved.reset();
   }
   m_Steps.push_back({.description = std::move(description), .graph = graph});
   ++m_Current;

   if (m_Steps.size() > s_MaxSteps + 1) {
      m_Steps.pop_front();
      --m_Current;
      if (m_Saved) {
         m_Saved = *m_Saved > 0 ? std::optional(*m_Saved - 1) : std::nullopt;
      }
   }
}


bool
GraphHistory::CanUndo() const {
   return m_Current > 0;
}


bool
GraphHistory::CanRedo() const {
   return m_Current + 1 < m_Steps.size();
}


// The description of a step is that of the edit that led to it, so undoing undoes the current
// step's edit, and redoing redoes the next step's.
std::string_view
GraphHistory::GetUndoDescription() const {
   return CanUndo() ? std::string_view(m_Steps[m_Current].description) : std::string_view();
}


std::string_view
GraphHistory::GetRedoDescription() const {
   return CanRedo() ? std::string_view(m_Steps[m_Current + 1].description) : std::string_view();
}


const Graph&
GraphHistory::Undo() {
   PKZL_CORE_ASSERT(CanUndo(), "There is nothing to undo");
   return m_Steps[--m_Current].graph;
}


const Graph&
GraphHistory::Redo() {
   PKZL_CORE_ASSERT(CanRedo(), "There is nothing to redo");
   return m_Steps[++m_Current].graph;
}


void
GraphHistory::MarkSaved() {
   m_Saved = m_Current;
}


bool
GraphHistory::IsSaved() const {
   return m_Saved == m_Current;
}

}
