#include "Pikzel/Asset/ModelData.h"

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace Pikzel {

namespace {

// A key's value. A cubic spline's keys each have an in-tangent, value and out-tangent.
rtm::vector4f
GetKeyValue(const AnimationChannelData& channel, const std::size_t key) {
   return channel.interpolation == AnimationInterpolation::CubicSpline ? channel.values[key * 3 + 1] : channel.values[key];
}


rtm::vector4f
Normalize(const rtm::vector4f quaternion) {
   return rtm::quat_to_vector(rtm::quat_normalize(rtm::vector_to_quat(quaternion)));
}

}


void
SetGltfEmission(MaterialData& material, const std::array<float, 3>& emissive) {
   const float peak = std::max({emissive[0], emissive[1], emissive[2]});
   if (!(peak > 0.0f)) {
      material.emissionLuminance = 0.0f;
      material.emissionColor = {1.0f, 1.0f, 1.0f};
      return;
   }
   material.emissionLuminance = peak * GltfEmissionLuminance;
   material.emissionColor = {emissive[0] / peak, emissive[1] / peak, emissive[2] / peak};
}


bool
NeedsTangents(const MaterialData& material) {
   return material.normalImage || (material.coatWeight > 0.0f && material.coatNormalImage) || material.specularRoughnessAnisotropy > 0.0f;
}


std::vector<rtm::matrix3x4f>
ComputeWorldTransforms(const ModelData& model) {
   std::vector<rtm::matrix3x4f> world(model.nodes.size(), rtm::matrix_identity());
   std::vector<bool> isVisited(model.nodes.size(), false);

   // Depth-first, with an explicit stack rather than recursion, so that a deep hierarchy
   // cannot overflow the call stack. A node is always visited after its parent, so its
   // parent's world transform is ready when it is needed. glTF forbids cycles and nodes
   // with two parents; isVisited guards against malformed files.
   std::vector<std::pair<uint32_t, rtm::vqvf>> stack;
   for (const uint32_t root : model.rootNodes) {
      stack.emplace_back(root, rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)));
   }
   while (!stack.empty()) {
      const auto [index, parentWorld] = stack.back();
      stack.pop_back();
      if (isVisited[index]) {
         continue;
      }
      isVisited[index] = true;

      // Combined part by part, as the scene combines entities' transforms (see
      // CombineTransforms in Scene/Components/Transform.h), so a model looks the same here as
      // once instantiated. Local first, then parent.
      const NodeData& node = model.nodes[index];
      const rtm::vqvf nodeWorld = rtm::vqv_mul(node.localTransform, parentWorld);
      world[index] = rtm::matrix_from_vqv(nodeWorld);
      for (const uint32_t child : node.children) {
         stack.emplace_back(child, nodeWorld);
      }
   }
   return world;
}


rtm::vector4f
SampleAnimationChannel(const AnimationChannelData& channel, const float time) {
   const bool isRotation = channel.path == AnimationPath::Rotation;
   const auto finish = [&](const rtm::vector4f value) {
      return isRotation ? Normalize(value) : value;
   };

   // The first key after time; the one before it is where interpolation starts.
   const auto next = std::ranges::upper_bound(channel.times, time);
   if (next == channel.times.begin()) {
      return finish(GetKeyValue(channel, 0));
   }
   if (next == channel.times.end()) {
      return finish(GetKeyValue(channel, channel.times.size() - 1));
   }
   const auto after = static_cast<std::size_t>(next - channel.times.begin());
   const std::size_t before = after - 1;
   const float interval = channel.times[after] - channel.times[before];
   const float s = interval > 0.0f ? (time - channel.times[before]) / interval : 0.0f;

   switch (channel.interpolation) {
      case AnimationInterpolation::Step:
         return finish(GetKeyValue(channel, before));

      case AnimationInterpolation::Linear: {
         const rtm::vector4f a = channel.values[before];
         const rtm::vector4f b = channel.values[after];
         if (!isRotation) {
            return rtm::vector_lerp(a, b, s);
         }
         // Spherical, as glTF asks for rotations, the shorter way round.
         rtm::quatf start = rtm::quat_normalize(rtm::vector_to_quat(a));
         rtm::quatf end = rtm::quat_normalize(rtm::vector_to_quat(b));
         if (rtm::quat_dot(start, end) < 0.0f) {
            end = rtm::quat_neg(end);
         }
         return rtm::quat_to_vector(rtm::quat_slerp(start, end, s));
      }

      case AnimationInterpolation::CubicSpline: {
         // glTF's cubic Hermite spline: the values at the two keys, and the tangents leaving
         // the first and arriving at the second, scaled by the time between them.
         const rtm::vector4f v0 = channel.values[before * 3 + 1];
         const rtm::vector4f outTangent = rtm::vector_mul(channel.values[before * 3 + 2], interval);
         const rtm::vector4f v1 = channel.values[after * 3 + 1];
         const rtm::vector4f inTangent = rtm::vector_mul(channel.values[after * 3], interval);
         const float s2 = s * s;
         const float s3 = s2 * s;
         rtm::vector4f result = rtm::vector_mul(v0, 2.0f * s3 - 3.0f * s2 + 1.0f);
         result = rtm::vector_add(result, rtm::vector_mul(outTangent, s3 - 2.0f * s2 + s));
         result = rtm::vector_add(result, rtm::vector_mul(v1, -2.0f * s3 + 3.0f * s2));
         result = rtm::vector_add(result, rtm::vector_mul(inTangent, s3 - s2));
         return finish(result);
      }
   }
   return finish(GetKeyValue(channel, before));
}

}
