#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/UI/DefaultFont.h"
#include "Pikzel/UI/UiContext.h"
#include "Pikzel/UI/UiDrawList.h"
#include "Pikzel/UI/UiInputActions.h"
#include "UI/TestFont.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace pk = Pikzel;

namespace {

// A 1920 x 1080 view filling a window of the same size, so that the cursor's position is in units.
struct TestUi {
   pk::JobPool jobs{{.name = "Background worker", .threadCount = 1}};
   pk::AssetManager assets{{}, jobs};
   pk::UiContext ui{assets};

   TestUi() {
      assets.Add(pk::GetDefaultFontId(), pk::FontAsset{.name = "Noto Sans", .font = GetTestFont()});
      ui.SetViewSize(1920.0f, 1080.0f);
      ui.SetViewport({.x = 0.0f, .y = 0.0f, .width = 1920.0f, .height = 1080.0f});
   }

   // Runs one frame with input, calling draw between its beginning and end, and returns what draw
   // returns.
   template<typename Draw>
   auto Frame(const pk::UiInput& input, Draw&& draw, const float deltaTime = 1.0f / 60.0f) {
      ui.BeginFrame(input, deltaTime);
      auto result = draw();
      ui.EndFrame();
      return result;
   }

   // The bounds of four vertices from first, in pixels: left, top, right, bottom.
   std::array<float, 4> GetQuadBounds(const size_t first) const {
      const auto& vertices = ui.GetDrawList().GetVertices();
      std::array<float, 4> bounds = {INFINITY, INFINITY, -INFINITY, -INFINITY};
      for (size_t i = first; i < first + 4; ++i) {
         bounds = {std::min(bounds[0], vertices[i].x), std::min(bounds[1], vertices[i].y), std::max(bounds[2], vertices[i].x), std::max(bounds[3], vertices[i].y)};
      }
      return bounds;
   }
};


// A button exactly 200 x 100 units, with no label to size it ("##" labels show nothing).
pk::UiButtonStyle
Box() {
   pk::UiButtonStyle style;
   style.padding = {0.0f, 0.0f};
   style.minSize = {200.0f, 100.0f};
   return style;
}


pk::UiInput
At(const float x, const float y) {
   return {.cursor = {x, y}};
}


pk::UiInput
Pressed(const float x, const float y) {
   return {.cursor = {x, y}, .isPointerDown = true, .isPointerPressed = true};
}


pk::UiInput
Held(const float x, const float y) {
   return {.cursor = {x, y}, .isPointerDown = true};
}


pk::UiInput
Released(const float x, const float y) {
   return {.cursor = {x, y}, .isPointerReleased = true};
}


pk::UiInput
Navigate(const float x, const float y) {
   return {.navigate = {x, y}};
}

}


TEST_CASE("A button is clicked by pressing and releasing the pointer over it", "[ui]") {
   TestUi test;
   const auto button = [&] {
      return test.ui.Button("##A", pk::UiAnchor::TopLeft, {100.0f, 100.0f}, Box());
   };

   // The first frame over it makes it hot; the press makes it active; the release clicks it.
   CHECK_FALSE(test.Frame(At(150.0f, 150.0f), button));
   CHECK(test.ui.GetHotId() == test.ui.GetId("##A"));
   CHECK_FALSE(test.Frame(Pressed(150.0f, 150.0f), button));
   CHECK(test.ui.GetActiveId() == test.ui.GetId("##A"));
   CHECK(test.Frame(Released(150.0f, 150.0f), button));
   CHECK(test.ui.GetActiveId() == 0);

   // Dragging off before releasing cancels the click.
   CHECK_FALSE(test.Frame(Pressed(150.0f, 150.0f), button));
   CHECK_FALSE(test.Frame(Held(500.0f, 500.0f), button));
   CHECK_FALSE(test.Frame(Released(500.0f, 500.0f), button));

   // A press and release within one frame is a click too.
   CHECK_FALSE(test.Frame(At(150.0f, 150.0f), button));
   CHECK(test.Frame({.cursor = {150.0f, 150.0f}, .isPointerPressed = true, .isPointerReleased = true}, button));
}


TEST_CASE("A button on top takes the pointer from one beneath it", "[ui]") {
   TestUi test;
   const auto buttons = [&] {
      const bool below = test.ui.Button("##Below", pk::UiAnchor::TopLeft, {100.0f, 100.0f}, Box());
      const bool above = test.ui.Button("##Above", pk::UiAnchor::TopLeft, {150.0f, 100.0f}, Box());
      return std::array{below, above};
   };
   test.Frame(At(200.0f, 150.0f), buttons);
   CHECK(test.ui.GetHotId() == test.ui.GetId("##Above"));
   test.Frame(Pressed(200.0f, 150.0f), buttons);
   CHECK((test.Frame(Released(200.0f, 150.0f), buttons) == std::array{false, true}));
}


TEST_CASE("The pointer is mapped from the window through the viewport", "[ui]") {
   TestUi test;
   // The view is drawn at half size, 100 by 50 pixels into the window.
   test.ui.SetViewport({.x = 100.0f, .y = 50.0f, .width = 960.0f, .height = 540.0f});
   const auto button = [&] {
      return test.ui.Button("##A", pk::UiAnchor::TopLeft, {100.0f, 100.0f}, Box());
   };
   test.Frame(At(100.0f + 75.0f, 50.0f + 75.0f), button);
   CHECK(test.ui.GetHotId() == test.ui.GetId("##A"));

   // Without the pointer, nothing is hovered or clicked.
   test.ui.SetViewport({.x = 100.0f, .y = 50.0f, .width = 960.0f, .height = 540.0f, .hasPointer = false});
   test.Frame(At(175.0f, 125.0f), button);
   CHECK(test.ui.GetHotId() == 0);
   CHECK_FALSE(test.Frame(Pressed(175.0f, 125.0f), button));
   CHECK_FALSE(test.Frame(Released(175.0f, 125.0f), button));
}


TEST_CASE("Submit clicks the focused button, which shows a focus ring", "[ui]") {
   TestUi test;
   const auto button = [&] {
      return test.ui.Button("##A", pk::UiAnchor::TopLeft, {100.0f, 100.0f}, Box(), true);
   };
   CHECK_FALSE(test.Frame({}, button));
   CHECK(test.ui.GetFocusedId() == test.ui.GetId("##A"));
   // The background and the ring's four sides.
   CHECK(test.ui.GetDrawList().GetVertices().size() == 20);
   CHECK(test.ui.WantsInput());

   CHECK(test.Frame({.isSubmitDown = true, .isSubmitPressed = true}, button));

   // Once the pointer moves, it shows the hover instead, and the ring goes.
   test.Frame(At(10.0f, 10.0f), button);
   test.Frame(At(20.0f, 10.0f), button);
   CHECK(test.ui.GetDrawList().GetVertices().size() == 4);
}


TEST_CASE("Navigation moves the focus to the nearest button in its direction", "[ui]") {
   TestUi test;
   // A 3 x 3 grid, numbered across then down.
   const auto grid = [&] {
      test.ui.SetFocusIfNone("##0");
      for (int i = 0; i < 9; ++i) {
         test.ui.Button("##" + std::to_string(i), pk::UiAnchor::TopLeft, {100.0f + 300.0f * static_cast<float>(i % 3), 100.0f + 200.0f * static_cast<float>(i / 3)}, Box());
      }
      return 0;
   };
   const auto focused = [&] {
      for (int i = 0; i < 9; ++i) {
         if (test.ui.GetFocusedId() == test.ui.GetId("##" + std::to_string(i))) {
            return i;
         }
      }
      return -1;
   };

   test.Frame({}, grid);
   CHECK(focused() == 0);
   test.Frame(Navigate(1.0f, 0.0f), grid);
   CHECK(focused() == 1);
   // Held, it does not move again until it repeats.
   test.Frame(Navigate(1.0f, 0.0f), grid);
   CHECK(focused() == 1);
   test.Frame({}, grid);
   test.Frame(Navigate(1.0f, 0.0f), grid);
   CHECK(focused() == 2);
   // Past the edge, it stays.
   test.Frame({}, grid);
   test.Frame(Navigate(1.0f, 0.0f), grid);
   CHECK(focused() == 2);
   // Down is -y, as on a stick.
   test.Frame({}, grid);
   test.Frame(Navigate(0.0f, -1.0f), grid);
   CHECK(focused() == 5);
   // Left from the middle of the right column stays in the middle row.
   test.Frame({}, grid);
   test.Frame(Navigate(-1.0f, 0.0f), grid);
   CHECK(focused() == 4);
   // Pushed less than halfway, nothing happens.
   test.Frame({}, grid);
   test.Frame(Navigate(0.0f, 0.3f), grid);
   CHECK(focused() == 4);
}


TEST_CASE("Holding a navigation direction repeats it after a delay", "[ui]") {
   TestUi test;
   const auto column = [&] {
      for (int i = 0; i < 3; ++i) {
         test.ui.Button("##" + std::to_string(i), pk::UiAnchor::TopLeft, {100.0f, 100.0f + 200.0f * static_cast<float>(i)}, Box());
      }
      return 0;
   };
   // With nothing focused, a press focuses the first button.
   test.Frame(Navigate(0.0f, -1.0f), column, 0.25f);
   CHECK(test.ui.GetFocusedId() == test.ui.GetId("##0"));
   test.Frame(Navigate(0.0f, -1.0f), column, 0.25f);
   CHECK(test.ui.GetFocusedId() == test.ui.GetId("##0"));
   test.Frame(Navigate(0.0f, -1.0f), column, 0.25f);
   CHECK(test.ui.GetFocusedId() == test.ui.GetId("##1"));
}


TEST_CASE("A widget's state is dropped when it is not called", "[ui]") {
   TestUi test;
   test.Frame({}, [&] {
      return test.ui.Button("##A", pk::UiAnchor::TopLeft, {100.0f, 100.0f}, Box(), true);
   });
   CHECK(test.ui.WantsInput());
   test.Frame({}, [] {
      return 0;
   });
   CHECK(test.ui.GetFocusedId() == 0);
   CHECK_FALSE(test.ui.WantsInput());
}


TEST_CASE("A column places its elements one after another", "[ui]") {
   TestUi test;
   test.Frame({}, [&] {
      test.ui.BeginLayout(pk::UiLayoutDirection::Column, pk::UiAnchor::TopLeft, {100.0f, 50.0f}, 400.0f, 10.0f);
      test.ui.Button("##A", pk::UiAnchor::Center, {0.0f, 0.0f}, Box());
      test.ui.Button("##B", pk::UiAnchor::Center, {0.0f, 0.0f}, Box());
      // A row in the column, of two buttons side by side, then a rectangle under it.
      test.ui.BeginLayout(pk::UiLayoutDirection::Row, pk::UiAnchor::Center, {0.0f, 0.0f}, 0.0f, 20.0f);
      test.ui.Button("##C", pk::UiAnchor::Center, {0.0f, 0.0f}, Box());
      test.ui.Button("##D", pk::UiAnchor::Center, {0.0f, 0.0f}, Box());
      test.ui.EndLayout();
      test.ui.Rect(pk::UiAnchor::Center, {0.0f, 0.0f}, {50.0f, 50.0f}, {1.0f, 1.0f, 1.0f, 1.0f});
      test.ui.EndLayout();
      return 0;
   });
   // Buttons in the column are stretched to its width; those in the row are not.
   CHECK((test.GetQuadBounds(0) == std::array{100.0f, 50.0f, 500.0f, 150.0f}));
   CHECK((test.GetQuadBounds(4) == std::array{100.0f, 160.0f, 500.0f, 260.0f}));
   CHECK((test.GetQuadBounds(8) == std::array{100.0f, 270.0f, 300.0f, 370.0f}));
   CHECK((test.GetQuadBounds(12) == std::array{320.0f, 270.0f, 520.0f, 370.0f}));
   CHECK((test.GetQuadBounds(16) == std::array{100.0f, 380.0f, 150.0f, 430.0f}));
}


TEST_CASE("A centred column settles one frame after its size is known", "[ui]") {
   TestUi test;
   const auto column = [&] {
      test.ui.BeginLayout(pk::UiLayoutDirection::Column, pk::UiAnchor::Center, {0.0f, 0.0f}, 400.0f);
      test.ui.Button("##A", pk::UiAnchor::TopLeft, {0.0f, 0.0f}, Box());
      test.ui.Button("##B", pk::UiAnchor::TopLeft, {0.0f, 0.0f}, Box());
      test.ui.EndLayout();
      return 0;
   };
   // Its first frame, it is placed as if it had no height.
   test.Frame({}, column);
   CHECK((test.GetQuadBounds(0) == std::array{760.0f, 540.0f, 1160.0f, 640.0f}));
   test.Frame({}, column);
   CHECK((test.GetQuadBounds(0) == std::array{760.0f, 440.0f, 1160.0f, 540.0f}));
}


TEST_CASE("Widget IDs come from their labels and the ID stack", "[ui]") {
   TestUi test;
   CHECK(test.ui.GetId("Play") == test.ui.GetId("Play"));
   CHECK(test.ui.GetId("Play##1") != test.ui.GetId("Play##2"));
   // After "###" only the suffix counts, so a label can change and stay the same widget.
   CHECK(test.ui.GetId("Windowed###Display") == test.ui.GetId("Full Screen###Display"));
   CHECK(test.ui.GetId("Windowed###Display") != test.ui.GetId("Windowed###Other"));
   const pk::UiId outside = test.ui.GetId("Load");
   test.ui.PushId("Slot 1");
   const pk::UiId first = test.ui.GetId("Load");
   test.ui.PopId();
   test.ui.PushId("Slot 2");
   const pk::UiId second = test.ui.GetId("Load");
   test.ui.PopId();
   CHECK(first != outside);
   CHECK(first != second);
   CHECK(test.ui.GetId("Load") == outside);
}


TEST_CASE("Stacks left open are closed when the frame ends", "[ui]") {
   TestUi test;
   test.Frame({}, [&] {
      test.ui.BeginLayout(pk::UiLayoutDirection::Column, pk::UiAnchor::TopLeft, {500.0f, 500.0f});
      test.ui.PushId("Unpopped");
      return 0;
   });
   // The next frame starts afresh: placed by its anchor, with the ID of no stack.
   test.Frame({}, [&] {
      return test.ui.Button("##A", pk::UiAnchor::TopLeft, {100.0f, 100.0f}, Box(), true);
   });
   CHECK(test.GetQuadBounds(0)[0] == 100.0f);
   CHECK(test.ui.GetFocusedId() == test.ui.GetId("##A"));
}


TEST_CASE("Clearing the UI forgets its state and hides the cursor", "[ui]") {
   TestUi test;
   test.ui.SetCursorVisible(true);
   test.Frame({}, [&] {
      return test.ui.Button("##A", pk::UiAnchor::TopLeft, {100.0f, 100.0f}, Box(), true);
   });
   test.ui.Clear();
   CHECK_FALSE(test.ui.IsCursorVisible());
   CHECK(test.ui.GetFocusedId() == 0);
   CHECK(test.ui.GetDrawList().IsEmpty());
}


TEST_CASE("Cancel is reported for the frame it was pressed in", "[ui]") {
   TestUi test;
   test.Frame({.isCancelPressed = true}, [&] {
      CHECK(test.ui.IsCancelPressed());
      return 0;
   });
   test.Frame({}, [&] {
      CHECK_FALSE(test.ui.IsCancelPressed());
      return 0;
   });
}


TEST_CASE("A project's own UI actions replace the defaults", "[ui]") {
   const std::vector<pk::InputAction> defaults = pk::MakeUiInputActions({});
   REQUIRE(defaults.size() == 3);
   CHECK(defaults[0].name == pk::UiNavigateAction);
   CHECK(defaults[0].type == pk::InputActionType::Axis2D);

   const std::vector<pk::InputAction> project = {
      {.name = "Jump", .type = pk::InputActionType::Button, .bindings = {{.source = pk::Key::Space}}},
      {.name = std::string(pk::UiSubmitAction), .type = pk::InputActionType::Button, .bindings = {{.source = pk::Key::F}}},
   };
   const std::vector<pk::InputAction> actions = pk::MakeUiInputActions(project);
   REQUIRE(actions.size() == 3);
   REQUIRE(actions[1].bindings.size() == 1);
   CHECK(std::get<pk::Key>(actions[1].bindings[0].source) == pk::Key::F);
   CHECK(actions[0].bindings.size() == defaults[0].bindings.size());
}


TEST_CASE("After the pointer is used, Submit shows the focus ring before it clicks", "[ui]") {
   TestUi test;
   const auto button = [&] {
      return test.ui.Button("##A", pk::UiAnchor::TopLeft, {100.0f, 100.0f}, Box(), true);
   };
   test.Frame(At(10.0f, 10.0f), button);
   test.Frame(At(20.0f, 10.0f), button);
   // The pointer moved, so the focused button shows no ring.
   CHECK(test.ui.GetDrawList().GetVertices().size() == 4);

   // The first Submit shows the ring, and does not click.
   CHECK_FALSE(test.Frame({.cursor = {20.0f, 10.0f}, .isSubmitDown = true, .isSubmitPressed = true}, button));
   CHECK(test.ui.GetDrawList().GetVertices().size() == 20);
   test.Frame(At(20.0f, 10.0f), button);
   CHECK(test.Frame({.cursor = {20.0f, 10.0f}, .isSubmitDown = true, .isSubmitPressed = true}, button));

   // With no pointer, as while the cursor is captured, the keys are in use, and Submit clicks.
   test.Frame(At(30.0f, 10.0f), button);
   test.ui.SetViewport({.x = 0.0f, .y = 0.0f, .width = 1920.0f, .height = 1080.0f, .hasPointer = false});
   CHECK(test.Frame({.isSubmitDown = true, .isSubmitPressed = true}, button));
}
