#include "PikzelEd/Panels/MixerPanel.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Scene/AudioSystem.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// The bottom of the meters. Quieter than this is as good as silent beside anything else.
constexpr float s_MinDecibels = -60.0f;
// How fast a meter falls from a peak, in decibels a second: slowly enough for the eye to catch a
// short sound's peak.
constexpr float s_FallRate = 30.0f;


float
ToDecibels(const float gain) {
   return gain > 0.0f ? std::max(20.0f * std::log10(gain), s_MinDecibels) : s_MinDecibels;
}


std::string
GetDecibelLabel(const float decibels) {
   return decibels > s_MinDecibels ? std::format("{:.1f} dB", decibels) : std::string("Silent");
}


// Two bars, left above right, filling what is left of the line. Above 0 dB, full scale, the Master
// is clipped, so a bar that reaches it is drawn in the warning colour.
void
DrawMeter(const std::array<float, 2>& levels) {
   const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), ImGui::GetFrameHeight());
   const ImVec2 topLeft = ImGui::GetCursorScreenPos();
   ImGui::Dummy(size);
   ImGui::SetItemTooltip("%s left, %s right", GetDecibelLabel(levels[0]).c_str(), GetDecibelLabel(levels[1]).c_str());

   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   const float gap = std::round(size.y * 0.1f);
   const float height = std::round((size.y - gap * 3.0f) * 0.5f);
   for (std::size_t channel = 0; channel < levels.size(); ++channel) {
      const float top = topLeft.y + gap + (height + gap) * static_cast<float>(channel);
      const float fraction = std::clamp(1.0f - levels[channel] / s_MinDecibels, 0.0f, 1.0f);
      drawList.AddRectFilled({topLeft.x, top}, {topLeft.x + size.x, top + height}, ImGui::GetColorU32(Theme::Background4));
      drawList.AddRectFilled({topLeft.x, top}, {topLeft.x + size.x * fraction, top + height}, ImGui::GetColorU32(levels[channel] >= 0.0f ? Theme::Warning : Theme::Accent));
   }
}

}


MixerPanel::MixerPanel(AudioSystem& audio, Mixer& mixer, const AudioMix& mix, ChangeFunction onChange)
: Panel("Mixer", PKZL_ICON_FADERS)
, m_Audio(audio)
, m_Mixer(mixer)
, m_Mix(mix)
, m_OnChange(std::move(onChange)) {
   for (std::array<float, 2>& levels : m_Levels) {
      levels.fill(s_MinDecibels);
   }
   SetOpenByDefault(false);
}


void
MixerPanel::OnImGui(EditorContext& context) {
   if (m_Audio.GetMixer() == nullptr) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("There is no audio device, so nothing is heard. The volumes can still be changed.");
   }
   DrawBuses(context.isPlaying);
   ImGui::Spacing();
   ImGui::SeparatorText("Voices");
   DrawVoices(context);
}


void
MixerPanel::DrawBuses(const bool isPlaying) {
   if (!ImGui::BeginTable("Buses", 4, ImGuiTableFlags_SizingFixedFit)) {
      return;
   }
   ImGui::TableSetupColumn("Bus");
   ImGui::TableSetupColumn("Volume", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
   ImGui::TableSetupColumn("Mute");
   ImGui::TableSetupColumn("Level", ImGuiTableColumnFlags_WidthStretch);
   ImGui::TableHeadersRow();

   for (std::size_t index = 0; index < AudioBusCount; ++index) {
      const AudioBus bus = static_cast<AudioBus>(index);
      const ScopedId id(static_cast<int>(index));
      ImGui::TableNextRow();

      ImGui::TableNextColumn();
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(AudioBusNames[index].data());

      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(-FLT_MIN);
      AudioMix mix = m_Mix;
      const EditResult result = Widgets::FloatValue("##Volume", mix.volumes[index], {.speed = 0.005f, .min = 0.0f, .max = MaxAudioBusVolume, .format = "%.2f"});
      if (result.isChanged || result.isFinished) {
         m_OnChange(mix, result.isFinished);
      }
      // What the game has the bus at, when it is not simply the project's.
      if (const float gameVolume = m_Audio.GetBusVolume(bus); gameVolume != 1.0f) {
         ImGui::SetItemTooltip("The project's volume: %s.\nThe game multiplies it by %.2f.", GetDecibelLabel(ToDecibels(m_Mix.volumes[index])).c_str(), gameVolume);
      } else {
         ImGui::SetItemTooltip("The project's volume: %s.", GetDecibelLabel(ToDecibels(m_Mix.volumes[index])).c_str());
      }

      ImGui::TableNextColumn();
      {
         const ScopedDisabled disabled(!isPlaying);
         bool isMuted = m_Audio.IsBusMuted(bus);
         if (ImGui::Checkbox("##Mute", &isMuted)) {
            m_Audio.SetBusMuted(bus, isMuted);
         }
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
         ImGui::SetTooltip("Silence the bus until play stops. Not saved.");
      }

      ImGui::TableNextColumn();
      const std::array<float, 2> peaks = m_Mixer.TakeBusPeaks(bus);
      for (std::size_t channel = 0; channel < peaks.size(); ++channel) {
         float& level = m_Levels[index][channel];
         level = std::max({ToDecibels(peaks[channel]), level - s_FallRate * ImGui::GetIO().DeltaTime, s_MinDecibels});
      }
      DrawMeter(m_Levels[index]);
   }
   ImGui::EndTable();
}


void
MixerPanel::DrawVoices(EditorContext& context) {
   const std::vector<AudioVoiceInfo> voices = m_Audio.ListVoices();
   const auto virtualCount = std::ranges::count(voices, true, &AudioVoiceInfo::isVirtual);
   ImGui::TextDisabled("%zu of %u, %zu of them virtual", voices.size(), Mixer::MaxVoices, static_cast<std::size_t>(virtualCount));
   ImGui::SetItemTooltip("A virtual voice is too quiet to hear, or on a muted bus. It keeps time without being mixed.");
   if (voices.empty() || !ImGui::BeginTable("Voices", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
      return;
   }
   ImGui::TableSetupColumn("Sound");
   ImGui::TableSetupColumn("Entity");
   ImGui::TableSetupColumn("Bus");
   ImGui::TableSetupColumn("Gain");
   ImGui::TableHeadersRow();
   for (std::size_t index = 0; index < voices.size(); ++index) {
      const AudioVoiceInfo& voice = voices[index];
      const ScopedId id(static_cast<int>(index));
      const ScopedColor color(ImGuiCol_Text, voice.isVirtual ? Theme::TextDisabled : Theme::Text);
      ImGui::TableNextRow();

      // The whole row selects the entity the sound comes from.
      ImGui::TableNextColumn();
      const AssetInfo* clip = context.assetDatabase.FindAsset(voice.clip);
      const bool isValid = context.scene.IsValid(voice.emitter);
      if (ImGui::Selectable(clip != nullptr ? clip->name.c_str() : "<unknown clip>", isValid && context.selection.Contains(voice.emitter), ImGuiSelectableFlags_SpanAllColumns) && isValid) {
         context.selection.Set(voice.emitter);
      }
      ImGui::TableNextColumn();
      // An entity just destroyed may still have a voice fading out.
      ImGui::TextUnformatted(isValid ? GetEntityLabel(context.scene, voice.emitter).c_str() : "<destroyed>");
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(AudioBusNames[GetBusIndex(voice.bus)].data());
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(voice.isVirtual ? "Virtual" : GetDecibelLabel(ToDecibels(voice.gain)).c_str());
   }
   ImGui::EndTable();
}

}
