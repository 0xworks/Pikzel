#include "Editor/EditorTestUtils.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelEd/UndoHistory.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/vector4f.h>

#include <array>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

namespace {

// Changes entity in place and records it, as a widget edited in a single frame does.
template<typename Change>
void
Edit(EditorFixture& editor, const pk::Entity entity, const std::string& description, Change&& change) {
   pk::EntityEditRecorder recorder;
   recorder.Begin(editor.scene, editor.components, entity);
   change();
   recorder.End(editor.context, true, false, description);
}


void
Rename(EditorFixture& editor, const pk::Entity entity, const std::string& name) {
   Edit(editor, entity, "Rename " + name, [&] {
      editor.scene.Get<pk::Name>(entity).Value = name;
   });
}


int
UndoAll(EditorFixture& editor) {
   int count = 0;
   while (editor.history.CanUndo()) {
      editor.Undo();
      ++count;
   }
   return count;
}

}


TEST_CASE("Every edit undoes and redoes to exactly the state it left", "[Editor][Undo]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   pk::Entity room;
   pk::Entity lamp;
   pk::Entity copy;

   // One of each kind of edit, including edits to entities that undoing destroys and redoing
   // recreates.
   const std::vector<std::function<void()>> edits = {
      [&] {
         room = pk::CreateEntity(editor.context, {});
      },
      [&] {
         lamp = pk::CreateEntity(editor.context, room);
      },
      [&] {
         Rename(editor, lamp, "Lamp");
      },
      [&] {
         Edit(editor, lamp, "Move Lamp", [&] {
            scene.Get<pk::Transform>(lamp).Translation = rtm::vector_set(1.0f, 2.0f, 3.0f);
         });
      },
      [&] {
         Edit(editor, lamp, "Add Light", [&] {
            scene.Add<pk::Light>(lamp, pk::Light{.Intensity = 800.0f});
         });
      },
      [&] {
         copy = pk::DuplicateEntities(editor.context, std::array{room}).at(0);
      },
      [&] {
         Edit(editor, lamp, "Remove Light", [&] {
            scene.Remove<pk::Light>(lamp);
         });
      },
      [&] {
         pk::MoveEntities(editor.context, std::array{lamp}, copy);
      },
      [&] {
         pk::MoveEntities(editor.context, std::array{copy}, {}, room);
      },
      [&] {
         pk::DeleteEntities(editor.context, std::array{copy});
      },
      [&] {
         pk::CreatePrimitive(editor.context, pk::PrimitiveShape::Box, room);
      },
   };
   std::vector<std::string> states = {editor.GetState()};
   for (const std::function<void()>& edit : edits) {
      edit();
      states.push_back(editor.GetState());
      REQUIRE(states.back() != states[states.size() - 2]);
   }

   // Twice, since the second time round restores entities the first recreated.
   for (int round = 0; round < 2; ++round) {
      for (std::size_t i = edits.size(); i > 0; --i) {
         INFO("Undoing step " << i - 1);
         REQUIRE(editor.history.CanUndo());
         editor.Undo();
         CHECK(editor.GetState() == states[i - 1]);
      }
      CHECK_FALSE(editor.history.CanUndo());
      for (std::size_t i = 0; i < edits.size(); ++i) {
         INFO("Redoing step " << i);
         REQUIRE(editor.history.CanRedo());
         editor.Redo();
         CHECK(editor.GetState() == states[i + 1]);
      }
      CHECK_FALSE(editor.history.CanRedo());
   }
}


TEST_CASE("Undo and redo do nothing without a step", "[Editor][Undo]") {
   EditorFixture editor;
   editor.scene.CreateEntity("Lamp");
   const std::string state = editor.GetState();

   CHECK_FALSE(editor.history.CanUndo());
   CHECK_FALSE(editor.history.CanRedo());
   CHECK(editor.history.GetUndoDescription().empty());
   CHECK(editor.history.GetRedoDescription().empty());
   CHECK(editor.history.Undo(editor.scene, editor.components).empty());
   CHECK(editor.history.Redo(editor.scene, editor.components).empty());
   CHECK(editor.GetState() == state);
   CHECK(editor.history.IsSaved());
}


TEST_CASE("The history names the steps undo and redo would apply", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   Rename(editor, lamp, "A");
   Rename(editor, lamp, "B");
   CHECK(editor.history.GetUndoDescription() == "Rename B");
   CHECK(editor.history.GetRedoDescription().empty());
   editor.Undo();
   CHECK(editor.history.GetUndoDescription() == "Rename A");
   CHECK(editor.history.GetRedoDescription() == "Rename B");
}


TEST_CASE("A new edit after undoing discards the undone steps", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   Rename(editor, lamp, "A");
   Rename(editor, lamp, "B");
   Rename(editor, lamp, "C");
   editor.Undo();
   editor.Undo();
   Rename(editor, lamp, "D");

   CHECK_FALSE(editor.history.CanRedo());
   CHECK(editor.scene.Get<pk::Name>(lamp).Value == "D");
   editor.Undo();
   CHECK(editor.scene.Get<pk::Name>(lamp).Value == "A");
   editor.Undo();
   CHECK(editor.scene.Get<pk::Name>(lamp).Value == "Lamp");
   CHECK_FALSE(editor.history.CanUndo());
}


TEST_CASE("Clearing the history forgets every step and counts as saved", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   Rename(editor, lamp, "A");
   Rename(editor, lamp, "B");
   editor.Undo();
   REQUIRE_FALSE(editor.history.IsSaved());
   editor.history.Clear();

   CHECK_FALSE(editor.history.CanUndo());
   CHECK_FALSE(editor.history.CanRedo());
   CHECK(editor.history.IsSaved());
   // The scene is left as it was.
   CHECK(editor.scene.Get<pk::Name>(lamp).Value == "A");
}


TEST_CASE("A document is saved whenever its history is at the step it was saved at", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   CHECK(editor.history.IsSaved());
   Rename(editor, lamp, "A");
   CHECK_FALSE(editor.history.IsSaved());
   editor.Undo();
   CHECK(editor.history.IsSaved());
   editor.Redo();
   CHECK_FALSE(editor.history.IsSaved());

   editor.history.MarkSaved();
   CHECK(editor.history.IsSaved());
   Rename(editor, lamp, "B");
   CHECK_FALSE(editor.history.IsSaved());
   editor.Undo();
   CHECK(editor.history.IsSaved());
   editor.Undo();
   CHECK_FALSE(editor.history.IsSaved());

   SECTION("Redoing to the saved step") {
      editor.Redo();
      CHECK(editor.history.IsSaved());
   }

   SECTION("Replacing the saved step, which can then not be reached") {
      // The new step is where the saved one was, but is not the same state.
      Rename(editor, lamp, "C");
      CHECK_FALSE(editor.history.IsSaved());
      editor.Undo();
      CHECK_FALSE(editor.history.IsSaved());
      editor.Redo();
      Rename(editor, lamp, "D");
      CHECK_FALSE(editor.history.IsSaved());

      editor.history.MarkSaved();
      CHECK(editor.history.IsSaved());
   }

   SECTION("Replacing only steps after the saved one") {
      editor.Redo();
      editor.Redo();
      editor.Undo();
      Rename(editor, lamp, "C");
      CHECK_FALSE(editor.history.IsSaved());
      editor.Undo();
      CHECK(editor.history.IsSaved());
   }
}


TEST_CASE("The history keeps the last 256 steps", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   for (int i = 1; i <= 256; ++i) {
      Rename(editor, lamp, std::to_string(i));
   }

   SECTION("Up to the limit, everything can be undone") {
      CHECK(UndoAll(editor) == 256);
      CHECK(editor.scene.Get<pk::Name>(lamp).Value == "Lamp");
      CHECK(editor.history.IsSaved());
   }

   SECTION("Past it, the oldest steps go, and the saved state with them") {
      Rename(editor, lamp, "257");
      Rename(editor, lamp, "258");
      CHECK(UndoAll(editor) == 256);
      CHECK(editor.scene.Get<pk::Name>(lamp).Value == "2");
      CHECK_FALSE(editor.history.IsSaved());
   }

   SECTION("A later saved step is still found once older ones have gone") {
      editor.Undo();
      editor.history.MarkSaved();
      editor.Redo();
      Rename(editor, lamp, "257");
      Rename(editor, lamp, "258");
      CHECK_FALSE(editor.history.IsSaved());
      for (int i = 0; i < 3; ++i) {
         editor.Undo();
      }
      CHECK(editor.scene.Get<pk::Name>(lamp).Value == "255");
      CHECK(editor.history.IsSaved());
   }

   SECTION("A saved state is kept until the step after it goes") {
      editor.history.MarkSaved();
      for (int i = 257; i <= 512; ++i) {
         Rename(editor, lamp, std::to_string(i));
      }
      CHECK(UndoAll(editor) == 256);
      CHECK(editor.scene.Get<pk::Name>(lamp).Value == "256");
      CHECK(editor.history.IsSaved());

      while (editor.history.CanRedo()) {
         editor.Redo();
      }
      Rename(editor, lamp, "513");
      CHECK(UndoAll(editor) == 256);
      CHECK_FALSE(editor.history.IsSaved());
   }
}


TEST_CASE("A drag over many frames is one step", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   const std::string before = editor.GetState();
   pk::EntityEditRecorder recorder;

   // Held, but not moved yet: nothing to record.
   recorder.Begin(editor.scene, editor.components, lamp);
   recorder.End(editor.context, false, true, "Unmoved");
   for (int frame = 1; frame <= 5; ++frame) {
      recorder.Begin(editor.scene, editor.components, lamp);
      editor.scene.Get<pk::Transform>(lamp).Translation = rtm::vector_set(static_cast<float>(frame), 0.0f, 0.0f);
      recorder.End(editor.context, true, true, frame == 1 ? "Move Lamp" : "Later frame");
      CHECK_FALSE(editor.history.CanUndo());
   }
   // Held still, then released with no change in that frame.
   recorder.Begin(editor.scene, editor.components, lamp);
   recorder.End(editor.context, false, true, {});
   recorder.Begin(editor.scene, editor.components, lamp);
   recorder.End(editor.context, false, false, {});
   const std::string after = editor.GetState();

   CHECK(editor.history.GetUndoDescription() == "Move Lamp");
   editor.Undo();
   CHECK(editor.GetState() == before);
   CHECK(editor.context.selection.GetActive() == lamp);
   CHECK_FALSE(editor.history.CanUndo());
   editor.Redo();
   CHECK(editor.GetState() == after);
}


TEST_CASE("Holding a widget without changing anything records nothing", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   pk::EntityEditRecorder recorder;
   for (const bool isUnderWay : {true, true, false}) {
      recorder.Begin(editor.scene, editor.components, lamp);
      recorder.End(editor.context, false, isUnderWay, "Nothing");
   }
   CHECK_FALSE(editor.history.CanUndo());
   CHECK(editor.history.IsSaved());
}


TEST_CASE("Each edit is recorded from the state just before it", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   pk::EntityEditRecorder recorder;
   const auto frame = [&](const std::string& name) {
      recorder.Begin(editor.scene, editor.components, lamp);
      editor.scene.Get<pk::Name>(lamp).Value = name;
      recorder.End(editor.context, true, false, name);
   };
   frame("A");
   frame("B");
   editor.Undo();
   CHECK(editor.scene.Get<pk::Name>(lamp).Value == "A");
   editor.Undo();
   CHECK(editor.scene.Get<pk::Name>(lamp).Value == "Lamp");
}


TEST_CASE("An edit left pending is recorded for the entity it was made to", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   const pk::Entity chair = editor.scene.CreateEntity("Chair");
   const std::string before = editor.GetState();
   pk::EntityEditRecorder recorder;
   recorder.Begin(editor.scene, editor.components, lamp);
   editor.scene.Get<pk::Name>(lamp).Value = "Torch";
   recorder.End(editor.context, true, true, "Rename Lamp");

   SECTION("Another entity being selected finishes it") {
      recorder.Begin(editor.scene, editor.components, chair);
      recorder.End(editor.context, false, false, {});
      REQUIRE(editor.history.CanUndo());
      editor.Undo();
      CHECK(editor.GetState() == before);
      CHECK(editor.context.selection.GetActive() == lamp);
   }

   SECTION("Its entity being gone drops it") {
      editor.scene.DestroyEntity(lamp);
      recorder.End(editor.context, false, false, {});
      CHECK_FALSE(editor.history.CanUndo());

      // The recorder is ready for the next edit.
      recorder.Begin(editor.scene, editor.components, chair);
      editor.scene.Get<pk::Name>(chair).Value = "Stool";
      recorder.End(editor.context, true, false, "Rename Chair");
      CHECK(editor.history.GetUndoDescription() == "Rename Chair");
   }
}


TEST_CASE("Undoing a deletion returns the entity deleted, and redoing it nothing", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity room = editor.scene.CreateEntity("Room");
   editor.scene.CreateEntity("Lamp", room);
   const pk::Id roomId = editor.GetId(room);
   pk::DeleteEntities(editor.context, std::array{room});

   const std::vector<pk::Entity> restored = editor.history.Undo(editor.scene, editor.components);
   REQUIRE(restored.size() == 1);
   CHECK(restored.front() == editor.scene.FindEntity(roomId));
   CHECK(editor.history.Redo(editor.scene, editor.components).empty());
}


TEST_CASE("A step without subjects selects the first entity of it that exists", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity room = editor.scene.CreateEntity("Room");
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   pk::SceneEdit edit{.description = "Change both"};
   for (const pk::Entity entity : {room, lamp}) {
      edit.changes.push_back({.before = pk::CaptureEntity(editor.scene, editor.components, entity), .after = pk::CaptureEntity(editor.scene, editor.components, entity)});
   }
   edit.changes.front().after.reset();
   editor.history.Record(std::move(edit));
   CHECK(editor.history.Undo(editor.scene, editor.components) == std::vector{room});
   CHECK(editor.history.Redo(editor.scene, editor.components) == std::vector{lamp});
}


TEST_CASE("A drag of several entities is one step, and undoing it keeps them selected", "[Editor][Undo]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp");
   const pk::Entity chair = editor.scene.CreateEntity("Chair");
   const pk::Entity table = editor.scene.CreateEntity("Table");
   editor.context.selection.Set({table, chair, lamp});
   const std::array dragged = {lamp, chair};
   const std::string before = editor.GetState();
   pk::EntityEditRecorder recorder;
   for (int frame = 1; frame <= 3; ++frame) {
      recorder.Begin(editor.scene, editor.components, dragged);
      for (const pk::Entity entity : dragged) {
         editor.scene.Get<pk::Transform>(entity).Translation = rtm::vector_set(static_cast<float>(frame), 0.0f, 0.0f);
      }
      recorder.End(editor.context, true, frame < 3, "Move 2 Entities");
   }
   const std::string after = editor.GetState();

   CHECK(editor.history.GetUndoDescription() == "Move 2 Entities");
   editor.Undo();
   CHECK(editor.GetState() == before);
   CHECK_FALSE(editor.history.CanUndo());
   CHECK_FALSE(editor.context.selection.Contains(table));
   CHECK(editor.context.selection.Contains(chair));
   // The active entity is still the active one, wherever it was among those dragged.
   CHECK(editor.context.selection.GetActive() == lamp);
   editor.Redo();
   CHECK(editor.GetState() == after);
   CHECK(editor.context.selection.GetActive() == lamp);
}
