#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Core/Assert.h"

#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <format>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

// The name of the joint on the other side of the body from the joint named name, by the naming
// conventions Skeleton::GetMirrorJoints lists; empty if the name follows none of them.
std::string
GetMirrorName(const std::string_view name) {
   static constexpr std::pair<std::string_view, std::string_view> suffixes[] = {{"_l", "_r"}, {"_L", "_R"}, {".l", ".r"}, {".L", ".R"}};
   for (const auto& [left, right] : suffixes) {
      for (const auto& [from, to] : {std::pair(left, right), std::pair(right, left)}) {
         if (name.size() > from.size() && name.ends_with(from)) {
            return std::string(name.substr(0, name.size() - from.size())).append(to);
         }
      }
   }
   static constexpr std::pair<std::string_view, std::string_view> words[] = {{"Left", "Right"}, {"left", "right"}};
   for (const auto& [left, right] : words) {
      for (const auto& [from, to] : {std::pair(left, right), std::pair(right, left)}) {
         if (const std::size_t at = name.find(from); at != std::string_view::npos) {
            return std::string(name.substr(0, at)).append(to).append(name.substr(at + from.size()));
         }
      }
   }
   return {};
}

}


Skeleton::Skeleton(std::vector<std::string> jointNames, std::vector<uint16_t> parents, std::vector<rtm::vqvf> restPose)
: m_JointNames(std::move(jointNames))
, m_Parents(std::move(parents))
, m_RestPose(std::move(restPose)) {
   const std::size_t jointCount = m_JointNames.size();
   if (m_Parents.size() != jointCount || m_RestPose.size() != jointCount) {
      throw std::invalid_argument(std::format("A skeleton has {} joint names, {} parents and {} rest transforms; they must all be the same", jointCount, m_Parents.size(), m_RestPose.size()));
   }
   if (jointCount > MaxJointCount) {
      throw std::invalid_argument(std::format("A skeleton has {} joints, more than the {} allowed", jointCount, MaxJointCount));
   }
   for (std::size_t i = 0; i < jointCount; ++i) {
      if (m_Parents[i] != NoParent && m_Parents[i] >= i) {
         throw std::invalid_argument(std::format("Joint {} ('{}') has parent {}, which does not come before it", i, m_JointNames[i], m_Parents[i]));
      }
   }

   m_ModelRestPose.resize(jointCount);
   LocalToModel(*this, m_RestPose, m_ModelRestPose);

   // A joint scaled to zero (as glTF uses to hide parts) has no inverse; it is given a scale
   // of 1 instead, which is as good as anything for a joint that collapses everything bound
   // to it.
   m_InverseModelRestPose.reserve(jointCount);
   for (const rtm::vqvf& transform : m_ModelRestPose) {
      m_InverseModelRestPose.push_back(rtm::vqv_inverse(transform, rtm::vector_set(1.0f)));
   }

   // Children come after their parents, so a joint's first child is the first later joint
   // that names it as parent, and a reverse pass meets every child before its parent.
   constexpr float noLength = -1.0f;
   m_JointLengths.assign(jointCount, noLength);
   std::vector<uint32_t> firstChild(jointCount, UINT32_MAX);
   for (std::size_t i = jointCount; i-- > 0;) {
      if (m_Parents[i] != NoParent) {
         firstChild[m_Parents[i]] = static_cast<uint32_t>(i);
      }
   }
   for (std::size_t i = 0; i < jointCount; ++i) {
      if (firstChild[i] != UINT32_MAX) {
         m_JointLengths[i] = rtm::vector_distance3(m_ModelRestPose[i].translation, m_ModelRestPose[firstChild[i]].translation);
      } else if (m_Parents[i] != NoParent) {
         // The parent comes first, and has a child (this joint), so its length is known.
         m_JointLengths[i] = 0.5f * m_JointLengths[m_Parents[i]];
      } else {
         m_JointLengths[i] = 0.0f;
      }
   }

   m_MirrorJoints.resize(jointCount);
   for (std::size_t i = 0; i < jointCount; ++i) {
      const std::string partnerName = GetMirrorName(m_JointNames[i]);
      const std::optional<uint16_t> partner = partnerName.empty() ? std::nullopt : FindJoint(partnerName);
      m_MirrorJoints[i] = partner.value_or(static_cast<uint16_t>(i));
   }
}


uint32_t
Skeleton::GetJointCount() const {
   return static_cast<uint32_t>(m_Parents.size());
}


std::span<const std::string>
Skeleton::GetJointNames() const {
   return m_JointNames;
}


std::span<const uint16_t>
Skeleton::GetParents() const {
   return m_Parents;
}


std::vector<uint16_t>
Skeleton::FindUnpairedJoints() const {
   std::vector<uint16_t> unpaired;
   for (std::size_t i = 0; i < m_JointNames.size(); ++i) {
      if (m_MirrorJoints[i] == i && !GetMirrorName(m_JointNames[i]).empty()) {
         unpaired.push_back(static_cast<uint16_t>(i));
      }
   }
   return unpaired;
}


std::span<const rtm::vqvf>
Skeleton::GetRestPose() const {
   return m_RestPose;
}


std::span<const rtm::vqvf>
Skeleton::GetModelRestPose() const {
   return m_ModelRestPose;
}


std::span<const rtm::vqvf>
Skeleton::GetInverseModelRestPose() const {
   return m_InverseModelRestPose;
}


std::span<const float>
Skeleton::GetJointLengths() const {
   return m_JointLengths;
}


std::span<const uint16_t>
Skeleton::GetMirrorJoints() const {
   return m_MirrorJoints;
}


std::optional<uint16_t>
Skeleton::FindJoint(const std::string_view name) const {
   for (std::size_t i = 0; i < m_JointNames.size(); ++i) {
      if (m_JointNames[i] == name) {
         return static_cast<uint16_t>(i);
      }
   }
   return std::nullopt;
}


void
LocalToModel(const Skeleton& skeleton, const std::span<const rtm::vqvf> local, const std::span<rtm::vqvf> model) {
   const std::span<const uint16_t> parents = skeleton.GetParents();
   PKZL_CORE_ASSERT(local.size() == parents.size() && model.size() == parents.size(), "LocalToModel needs one transform per joint");

   // Local first, then parent (see CombineTransforms). The parent's model transform is
   // already in model[], because parents come first.
   for (std::size_t i = 0; i < parents.size(); ++i) {
      model[i] = parents[i] == NoParent ? local[i] : rtm::vqv_mul(local[i], model[parents[i]]);
   }
}

}
