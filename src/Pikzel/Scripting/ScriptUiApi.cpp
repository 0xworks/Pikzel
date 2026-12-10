#include "Pikzel/Scripting/ScriptApi.h"

#include "Pikzel/Core/Log.h"
#include "Pikzel/UI/UiContext.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string_view>

// The UI functions C# scripts call, through NativeApi (see ScriptInterop.h): text, images,
// rectangles and buttons drawn on a canvas this frame, layout stacks, IDs and focus (Pikzel.Ui and
// Pikzel.UiCanvas; see UI/UiContext.h).
//
// Each takes the canvas to draw on. The screen, 0, is the only one so far; surfaces in the world
// will be canvases too (see "Canvases" in docs/RuntimeUI.md).
//
// They follow the same rules as ScriptApi.cpp's: nothing may escape, and nothing given is trusted.
// A canvas, anchor, alignment or direction that does not exist, or a number that is not finite, is
// refused rather than drawn somewhere unexpected.
namespace Pikzel {

namespace {

bool
AreFinite(const std::initializer_list<float> values) {
   return std::ranges::all_of(values, [](const float value) {
      return std::isfinite(value);
   });
}


bool
IsColorFinite(const ScriptColor& color) {
   return AreFinite({color.r, color.g, color.b, color.a});
}


bool
ToAnchor(const int32_t value, UiAnchor& anchor) {
   if (value < 0 || value > static_cast<int32_t>(UiAnchor::BottomRight)) {
      PKZL_CORE_LOG_ERROR("Script API: {} is not a UI anchor", value);
      return false;
   }
   anchor = static_cast<UiAnchor>(value);
   return true;
}


// The canvas's UI, if the context has one; one made outside a World has none, which is reported.
UiContext*
FindUi(ScriptContext* context, const uint64_t canvas) {
   if (!IsScriptContextValid(context)) {
      return nullptr;
   }
   if (canvas != 0) {
      PKZL_CORE_LOG_ERROR("Script API: {} is not a UI canvas", canvas);
      return nullptr;
   }
   if (context->ui == nullptr) {
      PKZL_CORE_LOG_ERROR("Script API called for the UI where there is none");
   }
   return context->ui;
}


bool
IsColorFiniteAll(const std::initializer_list<const ScriptColor*> colors) {
   return std::ranges::all_of(colors, [](const ScriptColor* color) {
      return IsColorFinite(*color);
   });
}


Color
ToColor(const ScriptColor& color) {
   return {color.r, color.g, color.b, color.a};
}


// A ScriptUiText as the UI's style, or false if any of it is out of range.
bool
ToTextStyle(const ScriptUiText& text, UiTextStyle& style) {
   if (!AreFinite({text.size, text.maxWidth, text.outlineWidth}) || !IsColorFinite(text.color) || !IsColorFinite(text.outlineColor)) {
      PKZL_CORE_LOG_ERROR("Script API: a text style's sizes and colours must be finite");
      return false;
   }
   if (text.align < 0 || text.align > static_cast<int32_t>(TextAlign::Right)) {
      PKZL_CORE_LOG_ERROR("Script API: {} is not a text alignment", text.align);
      return false;
   }
   style = {
      .font = {.High = text.font.high, .Low = text.font.low},
      .size = std::max(text.size, 0.0f),
      .color = {text.color.r, text.color.g, text.color.b, text.color.a},
      .align = static_cast<TextAlign>(text.align),
      .maxWidth = std::max(text.maxWidth, 0.0f),
      .outline = {.width = std::max(text.outlineWidth, 0.0f), .color = {text.outlineColor.r, text.outlineColor.g, text.outlineColor.b, text.outlineColor.a}},
   };
   return true;
}


int32_t
DrawUiText(ScriptContext* context, const uint64_t canvas, const char* text, const int32_t length, const ScriptUiText* style) {
   return CallSafely("DrawUiText", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      std::string_view view;
      UiTextStyle uiStyle;
      UiAnchor anchor = UiAnchor::TopLeft;
      if (!ui || !style || !ToScriptStringView(text, length, view) || !ToTextStyle(*style, uiStyle) || !ToAnchor(style->anchor, anchor) || !AreFinite({style->offset.x, style->offset.y})) {
         return 0;
      }
      ui->Text(view, anchor, {style->offset.x, style->offset.y}, uiStyle);
      return 1;
   });
}


int32_t
MeasureUiText(ScriptContext* context, const uint64_t canvas, const char* text, const int32_t length, const ScriptUiText* style, ScriptVector2* size) {
   return CallSafely("MeasureUiText", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      std::string_view view;
      UiTextStyle uiStyle;
      if (!ui || !style || !size || !ToScriptStringView(text, length, view) || !ToTextStyle(*style, uiStyle)) {
         return 0;
      }
      const rtm::float2f measured = ui->MeasureText(view, uiStyle);
      *size = {measured.x, measured.y};
      return 1;
   });
}


int32_t
DrawUiRect(ScriptContext* context, const uint64_t canvas, const int32_t anchor, const ScriptVector2* offset, const ScriptVector2* size, const ScriptColor* color) {
   return CallSafely("DrawUiRect", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      UiAnchor uiAnchor = UiAnchor::TopLeft;
      if (!ui || !offset || !size || !color || !ToAnchor(anchor, uiAnchor) || !AreFinite({offset->x, offset->y, size->x, size->y}) || !IsColorFinite(*color)) {
         return 0;
      }
      ui->Rect(uiAnchor, {offset->x, offset->y}, {size->x, size->y}, {color->r, color->g, color->b, color->a});
      return 1;
   });
}


int32_t
DrawUiImage(ScriptContext* context, const uint64_t canvas, const ScriptGuid* texture, const int32_t anchor, const ScriptVector2* offset, const ScriptVector2* size, const ScriptColor* tint) {
   return CallSafely("DrawUiImage", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      UiAnchor uiAnchor = UiAnchor::TopLeft;
      if (!ui || !texture || !offset || !size || !tint || !ToAnchor(anchor, uiAnchor) || !AreFinite({offset->x, offset->y, size->x, size->y}) || !IsColorFinite(*tint)) {
         return 0;
      }
      ui->Image({.High = texture->high, .Low = texture->low}, uiAnchor, {offset->x, offset->y}, {size->x, size->y}, {tint->r, tint->g, tint->b, tint->a});
      return 1;
   });
}


int32_t
GetUiScreenSize(ScriptContext* context, const uint64_t canvas, ScriptVector2* size) {
   return CallSafely("GetUiScreenSize", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      if (!ui || !size) {
         return 0;
      }
      const rtm::float2f screen = ui->GetScreenSize();
      *size = {screen.x, screen.y};
      return 1;
   });
}


int32_t
UiButton(ScriptContext* context, const uint64_t canvas, const char* label, const int32_t length, const ScriptUiButton* style) {
   return CallSafely("UiButton", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      std::string_view view;
      UiButtonStyle buttonStyle;
      UiAnchor anchor = UiAnchor::TopLeft;
      if (!ui || !style || !ToScriptStringView(label, length, view) || !ToTextStyle(style->text, buttonStyle.text) || !ToAnchor(style->text.anchor, anchor)) {
         return 0;
      }
      if (!AreFinite({style->text.offset.x, style->text.offset.y, style->padding.x, style->padding.y, style->minSize.x, style->minSize.y, style->focusWidth}) || !IsColorFiniteAll({&style->background, &style->hoveredBackground, &style->pressedBackground, &style->focusColor})) {
         PKZL_CORE_LOG_ERROR("Script API: a button style's sizes and colours must be finite");
         return 0;
      }
      buttonStyle.background = ToColor(style->background);
      buttonStyle.hoveredBackground = ToColor(style->hoveredBackground);
      buttonStyle.pressedBackground = ToColor(style->pressedBackground);
      buttonStyle.focusColor = ToColor(style->focusColor);
      buttonStyle.focusWidth = std::max(style->focusWidth, 0.0f);
      buttonStyle.padding = {std::max(style->padding.x, 0.0f), std::max(style->padding.y, 0.0f)};
      buttonStyle.minSize = {std::max(style->minSize.x, 0.0f), std::max(style->minSize.y, 0.0f)};
      return ui->Button(view, anchor, {style->text.offset.x, style->text.offset.y}, buttonStyle, style->isDefaultFocus != 0) ? 1 : 0;
   });
}


int32_t
BeginUiLayout(ScriptContext* context, const uint64_t canvas, const int32_t direction, const int32_t anchor, const ScriptVector2* offset, const float size, const float spacing) {
   return CallSafely("BeginUiLayout", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      UiAnchor uiAnchor = UiAnchor::TopLeft;
      if (!ui || !offset || !ToAnchor(anchor, uiAnchor)) {
         return 0;
      }
      if (direction < 0 || direction > static_cast<int32_t>(UiLayoutDirection::Row)) {
         PKZL_CORE_LOG_ERROR("Script API: {} is not a UI layout direction", direction);
         return 0;
      }
      if (!AreFinite({offset->x, offset->y, size, spacing})) {
         PKZL_CORE_LOG_ERROR("Script API: a layout stack's offset, size and spacing must be finite");
         return 0;
      }
      ui->BeginLayout(static_cast<UiLayoutDirection>(direction), uiAnchor, {offset->x, offset->y}, size, spacing);
      return 1;
   });
}


int32_t
EndUiLayout(ScriptContext* context, const uint64_t canvas) {
   return CallSafely("EndUiLayout", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      if (!ui) {
         return 0;
      }
      ui->EndLayout();
      return 1;
   });
}


int32_t
PushUiId(ScriptContext* context, const uint64_t canvas, const char* id, const int32_t length) {
   return CallSafely("PushUiId", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      std::string_view view;
      if (!ui || !ToScriptStringView(id, length, view)) {
         return 0;
      }
      ui->PushId(view);
      return 1;
   });
}


int32_t
PopUiId(ScriptContext* context, const uint64_t canvas) {
   return CallSafely("PopUiId", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      if (!ui) {
         return 0;
      }
      ui->PopId();
      return 1;
   });
}


int32_t
SetUiFocusIfNone(ScriptContext* context, const uint64_t canvas, const char* label, const int32_t length) {
   return CallSafely("SetUiFocusIfNone", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      std::string_view view;
      if (!ui || !ToScriptStringView(label, length, view)) {
         return 0;
      }
      ui->SetFocusIfNone(view);
      return 1;
   });
}


int32_t
GetUiState(ScriptContext* context, const uint64_t canvas, int32_t* wantsInput, int32_t* isCancelPressed) {
   return CallSafely("GetUiState", 0, [&] {
      UiContext* ui = FindUi(context, canvas);
      if (!ui || !wantsInput || !isCancelPressed) {
         return 0;
      }
      *wantsInput = ui->WantsInput() ? 1 : 0;
      *isCancelPressed = ui->IsCancelPressed() ? 1 : 0;
      return 1;
   });
}


int32_t
SetUiCursorVisible(ScriptContext* context, const int32_t isVisible) {
   return CallSafely("SetUiCursorVisible", 0, [&] {
      UiContext* ui = FindUi(context, 0);
      if (!ui) {
         return 0;
      }
      ui->SetCursorVisible(isVisible != 0);
      return 1;
   });
}

}


void
SetScriptUiApiFunctions(NativeApi& api) {
   api.drawUiText = &DrawUiText;
   api.measureUiText = &MeasureUiText;
   api.drawUiRect = &DrawUiRect;
   api.drawUiImage = &DrawUiImage;
   api.getUiScreenSize = &GetUiScreenSize;
   api.uiButton = &UiButton;
   api.beginUiLayout = &BeginUiLayout;
   api.endUiLayout = &EndUiLayout;
   api.pushUiId = &PushUiId;
   api.popUiId = &PopUiId;
   api.setUiFocusIfNone = &SetUiFocusIfNone;
   api.getUiState = &GetUiState;
   api.setUiCursorVisible = &SetUiCursorVisible;
}

}
