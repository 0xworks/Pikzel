#pragma once

#include "Pikzel/Core/Assert.h"

#include <cstddef>
#include <deque>
#include <string>
#include <string_view>
#include <utility>

namespace Pikzel {

// The undo and redo history of an asset editor's edited copy: one snapshot of the whole value per
// step, the first being the value as opened.
//
// Like GraphHistory (see PikzelImGui/GraphHistory.h), it keeps states rather than commands, so
// every kind of edit, from dragging a number to fitting every bone again, is undone the same way,
// and an editor needs no undo code per edit. The cost is a copy of the value per step, which is
// small for the assets edited this way (a ragdoll is a few dozen bones).
//
// The state before a step is the previous step's, so nothing needs capturing before an edit
// begins. An editor changes its copy in place and, once no edit is under way (no widget held, no
// handle dragged), compares the copy with GetCurrent and records it if it differs. A drag over
// many frames so becomes one step.
template<typename T>
class SnapshotHistory {
public:
   explicit SnapshotHistory(T state = {}) {
      Reset(std::move(state));
   }

   // Forgets every step, starting again from state, as when another asset is opened.
   void Reset(T state) {
      m_Steps.clear();
      m_Steps.push_back({.description = {}, .state = std::move(state)});
      m_Current = 0;
   }

   // Adds state after an edit as the newest step, discarding any steps that had been undone. The
   // oldest steps are dropped once there are more than s_MaxSteps.
   void Record(std::string description, T state) {
      m_Steps.erase(m_Steps.begin() + static_cast<std::ptrdiff_t>(m_Current) + 1, m_Steps.end());
      m_Steps.push_back({.description = std::move(description), .state = std::move(state)});
      ++m_Current;
      if (m_Steps.size() > s_MaxSteps + 1) {
         m_Steps.pop_front();
         --m_Current;
      }
   }

   // The state of the current step: what the edited copy was when last recorded, undone or redone.
   const T& GetCurrent() const {
      return m_Steps[m_Current].state;
   }

   bool CanUndo() const {
      return m_Current > 0;
   }

   bool CanRedo() const {
      return m_Current + 1 < m_Steps.size();
   }

   // The descriptions of the steps Undo and Redo would apply ("Remove Bone"). Empty if none. A
   // step's description is that of the edit that led to it, so undoing undoes the current step's
   // edit, and redoing redoes the next step's.
   std::string_view GetUndoDescription() const {
      return CanUndo() ? std::string_view(m_Steps[m_Current].description) : std::string_view();
   }

   std::string_view GetRedoDescription() const {
      return CanRedo() ? std::string_view(m_Steps[m_Current + 1].description) : std::string_view();
   }

   // Steps back or forward, returning the state to replace the edited copy with.
   const T& Undo() {
      PKZL_ASSERT(CanUndo(), "There is nothing to undo");
      return m_Steps[--m_Current].state;
   }

   const T& Redo() {
      PKZL_ASSERT(CanRedo(), "There is nothing to redo");
      return m_Steps[++m_Current].state;
   }

private:
   static constexpr std::size_t s_MaxSteps = 256;

   struct Step {
      std::string description;
      T state;
   };

   // m_Steps[m_Current] is the current state. Steps after it have been undone.
   std::deque<Step> m_Steps;
   std::size_t m_Current = 0;
};

}
