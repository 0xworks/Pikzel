#include "Pikzel/Scripting/ScriptApi.h"

#include "Pikzel/Core/Log.h"
#include "Pikzel/UI/UiContext.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string_view>

// The UI functions C# scripts call, through NativeApi (see ScriptInterop.h): text, images and
// rectangles drawn on the screen this frame (Pikzel.Ui; see UI/UiContext.h).
//
// They follow the same rules as ScriptApi.cpp's: nothing may escape, and nothing given is trusted.
// An anchor or alignment that does not exist, or a number that is not finite, is refused rather
// than drawn somewhere unexpected.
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


// The UI, if the context has one; one made outside a World has none, which is reported.
UiContext*
FindUi(ScriptContext* context) {
   if (!IsScriptContextValid(context)) {
      return nullptr;
   }
   if (context->ui == nullptr) {
      PKZL_CORE_LOG_ERROR("Script API called for the UI where there is none");
   }
   return context->ui;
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
DrawUiText(ScriptContext* context, const char* text, const int32_t length, const ScriptUiText* style) {
   return CallSafely("DrawUiText", 0, [&] {
      UiContext* ui = FindUi(context);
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
MeasureUiText(ScriptContext* context, const char* text, const int32_t length, const ScriptUiText* style, ScriptVector2* size) {
   return CallSafely("MeasureUiText", 0, [&] {
      UiContext* ui = FindUi(context);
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
DrawUiRect(ScriptContext* context, const int32_t anchor, const ScriptVector2* offset, const ScriptVector2* size, const ScriptColor* color) {
   return CallSafely("DrawUiRect", 0, [&] {
      UiContext* ui = FindUi(context);
      UiAnchor uiAnchor = UiAnchor::TopLeft;
      if (!ui || !offset || !size || !color || !ToAnchor(anchor, uiAnchor) || !AreFinite({offset->x, offset->y, size->x, size->y}) || !IsColorFinite(*color)) {
         return 0;
      }
      ui->Rect(uiAnchor, {offset->x, offset->y}, {size->x, size->y}, {color->r, color->g, color->b, color->a});
      return 1;
   });
}


int32_t
DrawUiImage(ScriptContext* context, const ScriptGuid* texture, const int32_t anchor, const ScriptVector2* offset, const ScriptVector2* size, const ScriptColor* tint) {
   return CallSafely("DrawUiImage", 0, [&] {
      UiContext* ui = FindUi(context);
      UiAnchor uiAnchor = UiAnchor::TopLeft;
      if (!ui || !texture || !offset || !size || !tint || !ToAnchor(anchor, uiAnchor) || !AreFinite({offset->x, offset->y, size->x, size->y}) || !IsColorFinite(*tint)) {
         return 0;
      }
      ui->Image({.High = texture->high, .Low = texture->low}, uiAnchor, {offset->x, offset->y}, {size->x, size->y}, {tint->r, tint->g, tint->b, tint->a});
      return 1;
   });
}


int32_t
GetUiScreenSize(ScriptContext* context, ScriptVector2* size) {
   return CallSafely("GetUiScreenSize", 0, [&] {
      UiContext* ui = FindUi(context);
      if (!ui || !size) {
         return 0;
      }
      const rtm::float2f screen = ui->GetScreenSize();
      *size = {screen.x, screen.y};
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
}

}
