#include "Pikzel/Animation/ClipContacts.h"
#include "Pikzel/Animation/Retarget.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace Pikzel {

namespace {

constexpr std::array<std::string_view, 4> s_ContactKinds = {"hand", "foot", "ball", "toe"};
constexpr std::size_t s_FootKind = 1;


// Which of s_ContactKinds the name is of, if any.
std::optional<std::size_t>
FindContactKind(const std::string_view name) {
   std::string lower(name);
   std::ranges::transform(lower, lower.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
   });
   for (std::size_t kind = 0; kind < s_ContactKinds.size(); ++kind) {
      if (lower.contains(s_ContactKinds[kind])) {
         return kind;
      }
   }
   return std::nullopt;
}


// Seconds between frames: the clip's frames are spread evenly from 0 to its duration.
float
GetFrameTime(const Clip& clip) {
   const uint32_t frameCount = clip.GetFrameCount();
   return frameCount > 1 ? clip.GetDuration() / static_cast<float>(frameCount - 1) : 0.0f;
}

}


std::vector<JointPathFrame>
MeasureJointPath(const Clip& clip, const Skeleton& skeleton, const uint16_t joint, const rtm::vqvf& toWorld) {
   if (clip.GetJointCount() != skeleton.GetJointCount()) {
      throw std::invalid_argument("The clip was not made for the skeleton: they have different numbers of joints");
   }
   if (joint >= skeleton.GetJointCount()) {
      throw std::invalid_argument("The joint to measure is not one of the skeleton's");
   }

   const uint32_t frameCount = clip.GetFrameCount();
   const float frameTime = GetFrameTime(clip);
   std::vector<rtm::vector4f> positions(frameCount);
   std::vector<JointPathFrame> path(frameCount);
   std::vector<rtm::vqvf> local(skeleton.GetJointCount());
   std::vector<rtm::vqvf> model(skeleton.GetJointCount());
   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      const float time = static_cast<float>(frame) * frameTime;
      SampleClip(clip, skeleton, time, local);
      LocalToModel(skeleton, local, model);
      // The model pose plays in place; the root track carries it through the clip's world.
      const rtm::vector4f offset = model[joint].translation;
      positions[frame] = rtm::vqv_mul_point3(offset, SampleRootMotion(clip, time));
      rtm::vector_store3(offset, &path[frame].rootOffset);
      rtm::vector_store3(positions[frame], &path[frame].position);
   }

   // Each frame's speed is its step to the next. A central difference, over the frames either side,
   // would be centred on the frame, but would count the frame a foot lands on as moving, as the
   // frame before it is a stride away.
   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      if (frameCount > 1 && frameTime > 0.0f) {
         const uint32_t from = frame + 1 < frameCount ? frame : frame - 1;
         const rtm::vector4f step = rtm::quat_mul_vector3(rtm::vector_mul(rtm::vector_sub(positions[from + 1], positions[from]), toWorld.scale), toWorld.rotation);
         const rtm::vector4f velocity = rtm::vector_div(step, rtm::vector_set(frameTime));
         path[frame].speed = rtm::vector_length3(rtm::vector_set(rtm::vector_get_x(velocity), 0.0f, rtm::vector_get_z(velocity)));
         path[frame].verticalSpeed = rtm::vector_get_y(velocity);
      }
   }
   return path;
}


std::vector<ClipContact>
FindClipContacts(const Clip& clip, const Skeleton& skeleton, const std::span<const uint16_t> joints, const ContactSettings& settings, const rtm::vqvf& toWorld) {
   if (clip.GetJointCount() != skeleton.GetJointCount()) {
      throw std::invalid_argument("The clip was not made for the skeleton: they have different numbers of joints");
   }
   // A clip of one frame holds a pose: nothing in it can be said to be planted.
   const uint32_t frameCount = clip.GetFrameCount();
   if (frameCount < 2) {
      return {};
   }
   const float frameTime = GetFrameTime(clip);

   std::vector<ClipContact> contacts;
   for (const uint16_t joint : joints) {
      const std::vector<JointPathFrame> path = MeasureJointPath(clip, skeleton, joint, toWorld);
      // Whether the step from the frame to the next is slow enough for both to be planted.
      const auto isStepSlow = [&](const uint32_t frame) {
         return path[frame].speed < settings.maxSpeed && std::abs(path[frame].verticalSpeed) < settings.maxVerticalSpeed;
      };
      uint32_t frame = 0;
      while (frame + 1 < frameCount) {
         if (!isStepSlow(frame)) {
            ++frame;
            continue;
         }
         const uint32_t start = frame;
         while (frame + 2 < frameCount && isStepSlow(frame + 1)) {
            ++frame;
         }
         const uint32_t end = frame + 1;
         frame = end;
         // With a little tolerance, as frame times are rarely exact: three frames at 30 fps are
         // 0.0999... s, and should count as the 0.1 s they are.
         if (static_cast<float>(end - start) * frameTime < settings.minDuration - 1e-4f) {
            continue;
         }
         ClipContact contact{
            .joint = joint,
            .startFrame = start,
            .endFrame = end,
            .startTime = static_cast<float>(start) * frameTime,
            .endTime = static_cast<float>(end) * frameTime,
            .rootOffset = path[start].rootOffset,
            .position = path[start].position,
         };
         const rtm::vector4f position = rtm::vector_load3(&contact.position);
         for (uint32_t f = start; f <= end; ++f) {
            const float distance = rtm::vector_length3(rtm::vector_sub(rtm::vector_load3(&path[f].position), position));
            contact.slide = std::max(contact.slide, distance);
         }
         contacts.push_back(contact);
      }
   }

   // Stable, so contacts starting together keep the joints' order.
   std::ranges::stable_sort(contacts, {}, &ClipContact::startFrame);
   return contacts;
}


std::vector<uint16_t>
FindLikelyContactJoints(const Skeleton& skeleton) {
   const std::span<const std::string> names = skeleton.GetJointNames();
   const std::span<const uint16_t> parents = skeleton.GetParents();
   std::vector<uint16_t> result;
   for (uint16_t joint = 0; joint < skeleton.GetJointCount(); ++joint) {
      const std::optional<std::size_t> kind = FindContactKind(names[joint]);
      if (!kind) {
         continue;
      }
      bool isUnderSameKind = false;
      for (uint16_t ancestor = parents[joint]; ancestor != NoParent; ancestor = parents[ancestor]) {
         if (FindContactKind(names[ancestor]) == kind) {
            isUnderSameKind = true;
            break;
         }
      }
      if (!isUnderSameKind) {
         result.push_back(joint);
      }
   }
   return result;
}


std::vector<ClipCurve>
MakeFootPlantCurves(const Clip& clip, const Skeleton& skeleton, const ContactSettings& settings, const rtm::vqvf& toWorld) {
   const std::span<const std::string> names = skeleton.GetJointNames();
   const std::vector<std::string> parts = NormalizeJointNames(skeleton);
   const uint32_t frameCount = clip.GetFrameCount();
   const float frameTime = GetFrameTime(clip);
   // Every contact, however short, so that one cut in two by the clip's ends can be told apart.
   ContactSettings anyDuration = settings;
   anyDuration.minDuration = 0.0f;

   std::vector<ClipCurve> curves;
   for (const uint16_t joint : FindLikelyContactJoints(skeleton)) {
      if (FindContactKind(names[joint]) != s_FootKind) {
         continue;
      }
      std::vector<ClipContact> contacts = FindClipContacts(clip, skeleton, {&joint, 1}, anyDuration, toWorld);
      if (contacts.empty()) {
         continue;
      }
      const float first = contacts.front().startFrame == 0 ? contacts.front().endTime : 0.0f;
      const float last = contacts.back().endFrame + 1 == frameCount ? contacts.back().endTime - contacts.back().startTime : 0.0f;
      std::erase_if(contacts, [&](const ClipContact& contact) {
         const bool isAtEnd = contact.startFrame == 0 || contact.endFrame + 1 == frameCount;
         const float duration = isAtEnd ? first + last : contact.endTime - contact.startTime;
         return duration < settings.minDuration - 1e-4f;
      });
      if (contacts.empty()) {
         continue;
      }

      std::string name = "Plant_" + names[joint];
      if (std::ranges::count(parts, parts[joint]) == 1) {
         if (parts[joint] == "foot left") {
            name = "LeftFootPlant";
         } else if (parts[joint] == "foot right") {
            name = "RightFootPlant";
         }
      }
      ClipCurve& curve = curves.emplace_back(ClipCurve{.name = std::move(name)});
      for (uint32_t frame = 0; frame < frameCount; ++frame) {
         const float time = static_cast<float>(frame) * frameTime;
         float value = 0.0f;
         for (const ClipContact& contact : contacts) {
            const float outside = std::max({contact.startTime - time, time - contact.endTime, 0.0f});
            value = std::max(value, 1.0f - (outside / FootPlantRampDuration));
         }
         curve.values.push_back(value);
      }
      if (std::ranges::all_of(curve.values, [&](const float value) {
             return value == curve.values.front();
          })) {
         curve.values.resize(1);
      }
   }
   return curves;
}

}
