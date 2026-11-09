#pragma once

#include <imgui.h>

// RAII guards for ImGui's push/pop pairs.
//
// ImGui keeps stacks of IDs, style values and colors: Push* changes what follows, and the
// matching Pop* must come before the end of the window, or ImGui asserts. With early returns
// and nested scopes it is easy to miss one. Each guard pushes in its constructor and pops in
// its destructor, so the pop cannot be forgotten, and the scope it applies to is visible:
//
//    {
//       const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
//       ImGui::Begin(...);
//    }
//
// Guards cannot be copied or moved: each owns exactly one push.
namespace Pikzel {

class ScopedId {
public:
   explicit ScopedId(const char* id) {
      ImGui::PushID(id);
   }

   explicit ScopedId(const void* id) {
      ImGui::PushID(id);
   }

   explicit ScopedId(const int id) {
      ImGui::PushID(id);
   }

   ~ScopedId() {
      ImGui::PopID();
   }

   ScopedId(const ScopedId&) = delete;
   ScopedId& operator=(const ScopedId&) = delete;
};


class ScopedStyle {
public:
   ScopedStyle(const ImGuiStyleVar variable, const float value) {
      ImGui::PushStyleVar(variable, value);
   }

   ScopedStyle(const ImGuiStyleVar variable, const ImVec2& value) {
      ImGui::PushStyleVar(variable, value);
   }

   ~ScopedStyle() {
      ImGui::PopStyleVar();
   }

   ScopedStyle(const ScopedStyle&) = delete;
   ScopedStyle& operator=(const ScopedStyle&) = delete;
};


class ScopedColor {
public:
   ScopedColor(const ImGuiCol slot, const ImVec4& color) {
      ImGui::PushStyleColor(slot, color);
   }

   ~ScopedColor() {
      ImGui::PopStyleColor();
   }

   ScopedColor(const ScopedColor&) = delete;
   ScopedColor& operator=(const ScopedColor&) = delete;
};


// Greys out and disables the widgets in its scope when isDisabled is true.
class ScopedDisabled {
public:
   explicit ScopedDisabled(const bool isDisabled = true) {
      ImGui::BeginDisabled(isDisabled);
   }

   ~ScopedDisabled() {
      ImGui::EndDisabled();
   }

   ScopedDisabled(const ScopedDisabled&) = delete;
   ScopedDisabled& operator=(const ScopedDisabled&) = delete;
};


// Draws the text in its scope with another font and/or size. A null font keeps the current
// one, and a size of 0 keeps the current size. Sizes are unscaled, like Theme::FontSize: ImGui
// applies the display scale itself.
class ScopedFont {
public:
   explicit ScopedFont(ImFont* font, const float size = 0.0f) {
      ImGui::PushFont(font, size);
   }

   ~ScopedFont() {
      ImGui::PopFont();
   }

   ScopedFont(const ScopedFont&) = delete;
   ScopedFont& operator=(const ScopedFont&) = delete;
};

}
