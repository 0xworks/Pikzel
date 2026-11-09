#include "PikzelEd/Panels/TimelinePanel.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>

#include <cfloat>
#include <cmath>
#include <optional>
#include <string>

namespace Pikzel {

namespace {

// The entity whose Animator plays for entity: entity itself, or the nearest one above it
// with an Animator. Null if there is none.
Entity FindAnimatorEntity(const Scene& scene, Entity entity) {
   while (!entity.IsNull()) {
      if (scene.Has<Animator>(entity)) {
         return entity;
      }
      entity = scene.GetParent(entity);
   }
   return {};
}


// A button drawn highlighted while what it starts is going on, such as playing forwards.
bool StateButton(const char* label, const bool isActive) {
   std::optional<ScopedColor> color;
   if (isActive) {
      color.emplace(ImGuiCol_Button, Theme::Accent);
   }
   return ImGui::Button(label);
}

}


TimelinePanel::TimelinePanel(AnimationSystem& animation)
: Panel("Timeline")
, m_Animation(animation) {}


void TimelinePanel::OnImGui(EditorContext& context) {
   Scene& scene = context.scene;
   const Entity entity = context.selection.IsNull() ? Entity{} : FindAnimatorEntity(scene, context.selection);
   if (entity.IsNull()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("Select a character (an entity with an Animator, or one below it) to control its clip.");
      return;
   }

   Animator& animator = scene.Get<Animator>(entity);
   const std::string label = GetEntityLabel(scene, entity);
   if (animator.Clip.IsNull()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("%s has no clip, and holds its rest pose. Choose a clip in the properties panel.", label.c_str());
      return;
   }
   const ClipAsset* clipAsset = m_Animation.FindClip(animator.Clip);
   if (clipAsset == nullptr) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("The clip of %s is loading, or failed to load (see the console).", label.c_str());
      return;
   }

   const Clip& clip = clipAsset->clip;
   const float duration = clip.GetDuration();
   const uint32_t lastFrame = clip.GetFrameCount() - 1;
   const auto currentFrame = static_cast<uint32_t>(std::lround(animator.Time * static_cast<float>(lastFrame)));

   // Stepping and jumping pause on a frame, so that it can be looked at.
   const auto pauseAt = [&](const uint32_t frame) {
      animator.PlaybackRate = 0.0f;
      animator.Time = lastFrame == 0 ? 0.0f : static_cast<float>(frame) / static_cast<float>(lastFrame);
   };
   // A clip that does not loop, and has stopped at the end it is asked to play towards, starts
   // again from the other end.
   const auto play = [&](const float direction) {
      if (!animator.IsLooping && (direction > 0.0f ? animator.Time >= 1.0f : animator.Time <= 0.0f)) {
         animator.Time = direction > 0.0f ? 0.0f : 1.0f;
      }
      animator.PlaybackRate = direction;
   };

   ImGui::Text("%s: %s", label.c_str(), clipAsset->name.c_str());

   if (ImGui::Button("|<")) {
      pauseAt(0);
   }
   ImGui::SetItemTooltip("First frame");
   ImGui::SameLine();
   if (ImGui::Button("<")) {
      pauseAt(currentFrame > 0 ? currentFrame - 1 : (animator.IsLooping ? lastFrame : 0));
   }
   ImGui::SetItemTooltip("Previous frame");
   ImGui::SameLine();
   if (StateButton("Reverse", animator.PlaybackRate < 0.0f)) {
      play(-1.0f);
   }
   ImGui::SetItemTooltip("Play backwards");
   ImGui::SameLine();
   if (StateButton("Pause", animator.PlaybackRate == 0.0f)) {
      animator.PlaybackRate = 0.0f;
   }
   ImGui::SameLine();
   if (StateButton("Play", animator.PlaybackRate > 0.0f)) {
      play(1.0f);
   }
   ImGui::SameLine();
   if (ImGui::Button(">")) {
      pauseAt(currentFrame < lastFrame ? currentFrame + 1 : (animator.IsLooping ? 0 : lastFrame));
   }
   ImGui::SetItemTooltip("Next frame");
   ImGui::SameLine();
   if (ImGui::Button(">|")) {
      pauseAt(lastFrame);
   }
   ImGui::SetItemTooltip("Last frame");

   ImGui::SameLine();
   {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::Text("Frame %u of %u, %.2f of %.2f s, speed %.2fx%s", currentFrame, lastFrame, animator.Time * duration, duration, animator.Speed, animator.IsLooping ? ", looping" : "");
   }

   // Dragging the bar pauses the clip and moves it to the time dragged to.
   float seconds = animator.Time * duration;
   ImGui::SetNextItemWidth(-FLT_MIN);
   if (ImGui::SliderFloat("##Time", &seconds, 0.0f, duration, "%.2f s")) {
      animator.PlaybackRate = 0.0f;
      animator.Time = duration > 0.0f ? seconds / duration : 0.0f;
   }
}

}
