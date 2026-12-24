#include "PikzelEd/SnapshotHistory.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace pk = Pikzel;


TEST_CASE("A snapshot history steps back and forward through states", "[Editor][Undo]") {
   pk::SnapshotHistory<std::string> history("opened");
   CHECK(history.GetCurrent() == "opened");
   CHECK_FALSE(history.CanUndo());
   CHECK_FALSE(history.CanRedo());
   CHECK(history.GetUndoDescription().empty());
   CHECK(history.GetRedoDescription().empty());

   history.Record("First", "one");
   history.Record("Second", "two");
   CHECK(history.GetCurrent() == "two");
   CHECK(history.GetUndoDescription() == "Second");
   CHECK_FALSE(history.CanRedo());

   CHECK(history.Undo() == "one");
   CHECK(history.GetCurrent() == "one");
   CHECK(history.GetUndoDescription() == "First");
   CHECK(history.GetRedoDescription() == "Second");
   CHECK(history.Undo() == "opened");
   CHECK_FALSE(history.CanUndo());
   CHECK(history.GetRedoDescription() == "First");

   CHECK(history.Redo() == "one");
   CHECK(history.Redo() == "two");
   CHECK_FALSE(history.CanRedo());
}


TEST_CASE("Recording in a snapshot history discards the steps that were undone", "[Editor][Undo]") {
   pk::SnapshotHistory<int> history(0);
   history.Record("One", 1);
   history.Record("Two", 2);
   history.Undo();
   history.Record("Three", 3);

   CHECK(history.GetCurrent() == 3);
   CHECK_FALSE(history.CanRedo());
   CHECK(history.Undo() == 1);
   CHECK(history.Undo() == 0);
   CHECK_FALSE(history.CanUndo());
}


TEST_CASE("Resetting a snapshot history forgets every step", "[Editor][Undo]") {
   pk::SnapshotHistory<int> history(0);
   history.Record("One", 1);
   history.Record("Two", 2);
   history.Undo();
   history.Reset(10);

   CHECK(history.GetCurrent() == 10);
   CHECK_FALSE(history.CanUndo());
   CHECK_FALSE(history.CanRedo());
}


TEST_CASE("A snapshot history keeps the last 256 steps", "[Editor][Undo]") {
   pk::SnapshotHistory<int> history(0);
   for (int i = 1; i <= 256; ++i) {
      history.Record("Step", i);
   }
   int undoCount = 0;
   while (history.CanUndo()) {
      history.Undo();
      ++undoCount;
   }
   // Every step can still be undone, back to the state as opened.
   CHECK(undoCount == 256);
   CHECK(history.GetCurrent() == 0);

   while (history.CanRedo()) {
      history.Redo();
   }
   history.Record("Step", 257);
   CHECK(history.GetCurrent() == 257);
   undoCount = 0;
   while (history.CanUndo()) {
      history.Undo();
      ++undoCount;
   }
   CHECK(undoCount == 256);
   CHECK(history.GetCurrent() == 1);
}
