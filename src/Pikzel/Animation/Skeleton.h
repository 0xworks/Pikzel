#pragma once

#include <rtm/types.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The skeleton: the hierarchy of joints that a pose describes.
//
// A skeleton is stored as parallel arrays (structure of arrays), indexed by joint. Every
// per-joint array elsewhere in the animation system (a pose, a clip's tracks, a bone mask)
// uses the same indices, so joint i of a pose is always joint i of its skeleton, with no
// lookup by name.
//
// Parents come before children: parents[i] < i for every joint other than a root. The
// constructor checks this, once. It is what lets a pose be taken from joint-local to model
// space in a single forward loop (LocalToModel), with no recursion and no visited flags,
// since a joint's parent has always been done before the joint itself. The glTF importer
// orders joints this way (see SplitModel).
//
// Transforms are rtm::vqvf (rotation, translation and non-uniform scale), combined part by
// part with rtm::vqv_mul, as the scene combines entities' transforms (CombineTransforms in
// Scene/Components/Transform.h), so that a skeleton and the scene agree about what a
// hierarchy of transforms means.
//
// "Model space" for a skeleton is the space of its root joint's parent: the space of the
// entity that holds its SkeletonPose (see Scene/Components/SkeletonPose.h). The skeleton
// itself does not know where that is.
//
// The skeleton does not change once made. Data derived from the rest pose, which retargeting,
// additive blending, IK and debug drawing all need, is computed once by the constructor
// rather than by each of them every frame.
namespace Pikzel {

// The parent of a root joint.
inline constexpr uint16_t NoParent = std::numeric_limits<uint16_t>::max();

// Joint indices are 16-bit, NoParent excluded. Far more than any character needs.
inline constexpr std::size_t MaxJointCount = NoParent;

class Skeleton {
public:
   // An empty skeleton, with no joints.
   Skeleton() = default;

   // restPose holds each joint's transform relative to its parent (or, for a root, to model
   // space): the pose the skeleton is in when nothing animates it, which for an imported
   // character is the pose it was bound to its meshes in. Throws std::invalid_argument if
   // the arrays differ in length, there are more than MaxJointCount joints, or a joint's
   // parent does not come before it.
   Skeleton(std::vector<std::string> jointNames, std::vector<uint16_t> parents, std::vector<rtm::vqvf> restPose);

   uint32_t GetJointCount() const;

   std::span<const std::string> GetJointNames() const;
   std::span<const uint16_t> GetParents() const;
   std::span<const rtm::vqvf> GetRestPose() const;

   // Derived from the rest pose: each joint's rest transform in model space, and its inverse.
   std::span<const rtm::vqvf> GetModelRestPose() const;
   std::span<const rtm::vqvf> GetInverseModelRestPose() const;

   // Derived from the rest pose: how long each joint's bone is, for drawing the skeleton and
   // for IK chains. A joint's bone reaches to its first child, so its length is the distance
   // between them in the model rest pose. A leaf joint has no child to measure to, and is
   // given half its parent's length; a lone root joint, zero.
   std::span<const float> GetJointLengths() const;

   // Derived from the names: each joint's mirror partner, for playing clips mirrored (see
   // Mirror.h). A joint whose name ends in _l, _L, .l or .L is paired with the joint of the same
   // name ending in the other side's letter, and one whose name holds Left or left with the joint
   // whose name holds Right or right there instead (Mixamo's mixamorig:LeftHand), and the other
   // way round. A joint with no partner, such as one on the middle line, is its own.
   std::span<const uint16_t> GetMirrorJoints() const;
   // The joints whose names name a side, by the conventions above, but whose partner's name is
   // not in the skeleton (hand_l with no hand_r, or one spelt Hand_R): mirrored, each stays on its
   // own side. For tools to warn of; usually a naming mismatch.
   std::vector<uint16_t> FindUnpairedJoints() const;

   // The first joint with the name, if any.
   std::optional<uint16_t> FindJoint(std::string_view name) const;

private:
   std::vector<std::string> m_JointNames;
   std::vector<uint16_t> m_Parents;
   std::vector<rtm::vqvf> m_RestPose;

   std::vector<rtm::vqvf> m_ModelRestPose;
   std::vector<rtm::vqvf> m_InverseModelRestPose;
   std::vector<float> m_JointLengths;
   std::vector<uint16_t> m_MirrorJoints;
};

// The name for the other side of the body from name, by the naming conventions
// Skeleton::GetMirrorJoints lists; empty if name follows none of them. For joints, and for what else
// is named for a side (see MirrorCurves in Curves.h).
std::string GetMirrorName(std::string_view name);

// Takes a pose from joint-local space (each joint relative to its parent) to model space,
// one forward pass in joint order. local and model must both have one transform per joint
// of skeleton, and must not overlap.
void LocalToModel(const Skeleton& skeleton, std::span<const rtm::vqvf> local, std::span<rtm::vqvf> model);

}
