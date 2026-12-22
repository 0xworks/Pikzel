#include "PikzelPlayer/FrameRateCounter.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/UI/DefaultFont.h"
#include "Pikzel/UI/Font.h"
#include "Pikzel/UI/TextLayout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>

namespace Pikzel {

namespace {

// How often the numbers change, in seconds.
constexpr float s_UpdateInterval = 0.5f;

// In pixels on a screen 1080 pixels tall, as the loading screen's sizes are.
constexpr float s_ReferenceHeight = 1080.0f;
constexpr float s_TextSize = 24.0f;
constexpr float s_Margin = 12.0f;
constexpr float s_Padding = 8.0f;

const Color s_TextColor = Color::FromSrgbHex(0xF3F4F6);
const Color s_BackgroundColor = Color::FromSrgbHex(0x0E0F13, 0.75f);

}


FrameRateCounter::FrameRateCounter(AssetManager& assets)
: m_Font(assets.Load<FontAsset>(GetDefaultFontId())) {}


void
FrameRateCounter::Update(const InputFrame& input, const float deltaTime) {
   const auto isDown = [&](const Key key) {
      return input.keysDown.test(static_cast<std::size_t>(key));
   };
   const bool isControlDown = isDown(Key::LeftControl) || isDown(Key::RightControl);
   const bool isShiftDown = isDown(Key::LeftShift) || isDown(Key::RightShift);
   if (isControlDown && isShiftDown && input.keysPressed.test(static_cast<std::size_t>(Key::F11))) {
      m_IsVisible = !m_IsVisible;
   }

   ++m_FrameCount;
   m_Time += deltaTime;
   m_LongestFrame = std::max(m_LongestFrame, deltaTime);
   if (m_Time >= s_UpdateInterval) {
      const float frameCount = static_cast<float>(m_FrameCount);
      m_Text = std::format("{:.0f} fps   {:.1f} ms   longest {:.1f} ms", frameCount / m_Time, 1000.0f * m_Time / frameCount, 1000.0f * m_LongestFrame);
      m_FrameCount = 0;
      m_Time = 0.0f;
      m_LongestFrame = 0.0f;
   }
}


bool
FrameRateCounter::IsVisible() const {
   return m_IsVisible;
}


void
FrameRateCounter::Draw(UiDrawList& drawList, const float height) const {
   const FontAsset* fontAsset = m_Font.Get();
   if (!m_IsVisible || fontAsset == nullptr || m_Text.empty()) {
      return;
   }
   const float scale = height / s_ReferenceHeight;
   const float margin = std::round(s_Margin * scale);
   const float padding = std::round(s_Padding * scale);
   const TextLayout text = LayoutText(fontAsset->font, m_Text, {.size = s_TextSize * scale});
   drawList.AddRect(margin, margin, margin + text.width + 2.0f * padding, margin + text.height + 2.0f * padding, s_BackgroundColor);
   drawList.AddText(GetDefaultFontId(), fontAsset->font, text, margin + padding, margin + padding, 1.0f, s_TextColor);
}

}
