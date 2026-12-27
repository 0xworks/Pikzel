#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Animation/Skeleton.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace Pikzel {

namespace {

// Adds weight times each of added's values to the value of the same name, or to 0 where values
// has none.
void
AddScaled(CurveValues& values, const std::span<const CurveValue> added, const float weight) {
   for (const CurveValue& curve : added) {
      const auto found = std::ranges::lower_bound(values, curve.name, {}, &CurveValue::name);
      if (found != values.end() && found->name == curve.name) {
         found->value += curve.value * weight;
      } else {
         values.insert(found, {.name = curve.name, .value = curve.value * weight});
      }
   }
}


// The value at time of keys sorted by time.
float
SampleKeys(const std::span<const CurveKey> keys, const float time) {
   if (keys.empty()) {
      return 0.0f;
   }
   const auto after = std::ranges::upper_bound(keys, time, {}, &CurveKey::time);
   if (after == keys.begin()) {
      return keys.front().value;
   }
   if (after == keys.end()) {
      return keys.back().value;
   }
   // The key after is later than time and the one before is not, so they are never at one time.
   const CurveKey& before = *std::prev(after);
   return std::lerp(before.value, after->value, (time - before.time) / (after->time - before.time));
}

}


std::optional<float>
FindCurveValue(const std::span<const CurveValue> values, const std::string_view name) {
   const auto found = std::ranges::lower_bound(values, name, {}, &CurveValue::name);
   return found != values.end() && found->name == name ? std::optional(found->value) : std::nullopt;
}


void
SampleCurves(const Clip& clip, const float time, CurveValues& values) {
   // The clip keeps its curves sorted by name. Names are assigned over the old ones, which reuses
   // their memory.
   const std::span<const ClipCurve> curves = clip.GetCurves();
   values.resize(curves.size());
   for (std::size_t i = 0; i < curves.size(); ++i) {
      values[i].name = curves[i].name;
      values[i].value = SampleCurve(clip, curves[i], time);
   }
}


void
BlendCurves(CurveValues& values, const std::span<const CurveValue> other, const float weight) {
   for (CurveValue& curve : values) {
      curve.value *= 1.0f - weight;
   }
   AddScaled(values, other, weight);
}


void
AddCurves(CurveValues& values, const std::span<const CurveValue> additive, const float weight) {
   AddScaled(values, additive, weight);
}


void
MirrorCurves(CurveValues& values) {
   for (CurveValue& curve : values) {
      if (std::string mirrored = GetMirrorName(curve.name); !mirrored.empty()) {
         curve.name = std::move(mirrored);
      }
   }
   std::ranges::sort(values, {}, &CurveValue::name);
}


ClipCurve
MakeClipCurve(const KeyedCurve& curve, const float duration, const uint32_t frameCount) {
   std::vector<CurveKey> keys = curve.keys;
   std::ranges::stable_sort(keys, {}, &CurveKey::time);
   ClipCurve result{.name = curve.name};
   const float frameTime = frameCount > 1 ? duration / static_cast<float>(frameCount - 1) : 0.0f;
   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      result.values.push_back(SampleKeys(keys, static_cast<float>(frame) * frameTime));
   }
   // As for a joint's tracks, one value stands for every frame of a curve that does not change.
   if (std::ranges::all_of(result.values, [&](const float value) {
          return value == result.values.front();
       })) {
      result.values.resize(1);
   }
   return result;
}


KeyedCurve
MakeKeyedCurve(const ClipCurve& curve, const float duration) {
   KeyedCurve result{.name = curve.name};
   const std::size_t count = curve.values.size();
   for (std::size_t i = 0; i < count; ++i) {
      if (i > 0 && i + 1 < count) {
         const float slopeChange = (curve.values[i + 1] - curve.values[i]) - (curve.values[i] - curve.values[i - 1]);
         if (std::abs(slopeChange) < 1e-4f) {
            continue;
         }
      }
      const float time = count > 1 ? duration * static_cast<float>(i) / static_cast<float>(count - 1) : 0.0f;
      result.keys.push_back({.time = time, .value = curve.values[i]});
   }
   return result;
}

}
