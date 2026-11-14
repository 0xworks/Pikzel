#pragma once

#include "Pikzel/Animation/Skeleton.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Retargeting: playing animation made for one skeleton (the source) on another (the target),
// whose joints may be named, numbered, proportioned and oriented differently.
//
// Joint map
// ---------
// Each target joint is paired with the source joint of the same name. Failing that, names are
// normalised (see NormalizeJointName), which makes different rigs' names for one part of the body
// alike: Mixamo's "mixamorig:LeftUpLeg", Unreal's "thigh_l" and Quaternius' "upperleg.l" all
// become "leg left". Normalising is a long list of special cases, Hazel's idea, made stricter here
// by matching whole names rather than parts of them.
//
// Naming schemes disagree most about the joints along a limb (upper arm or arm, forearm or lower
// arm, calf or leg or shin) and how many spine joints there are, so normalising gives all of a
// limb's joints one name, "arm" or "leg", and the joints named alike are paired as chains instead,
// by their order from the body outwards: the first of one rig's arm joints with the first of the
// other's. Chains of different lengths pair their ends (the bottom and top of a spine of three
// joints with those of a spine of two), and the joints between are spread evenly.
//
// Each source joint drives one target joint at most. A target joint with no source joint keeps its
// rest pose relative to its parent, and so simply follows it: a target's extra joints (a cape, a
// weapon bone, twist joints) ride along, and a source's extra joints are ignored. Joints named
// "root" are never paired: rigs add one to stand the skeleton on the ground or to carry root
// motion, and pairing it would put it at the top of the mapped hierarchy in the hips' place, so
// that the hips' movement was not carried over (see Translation below).
//
// Rotation
// --------
// Two rigs rarely agree about how a joint's own axes point: one may have every bone's X axis
// along the bone, another Y. Copying joint-local rotations from one to the other would then
// twist every limb. What the rigs do agree about is what the animation does to the character as
// seen from outside: the forearm swings forward by so much. So a joint's rotation is carried over
// as a change from its rest pose in model space, which no joint's own axes enter into:
//
//    sourceModel = sourceRestModel D      D, the change, in the source's model space
//    targetModel = targetRestModel D'     D' = C⁻¹ D C, the same change in the target's
//    targetLocal = targetModel parentModel⁻¹
//
// (Rotations apply left to right, as rtm::quat_mul does: sourceRestModel first, then D.) C turns
// the source's model space to the target's (see Orientation below), and parentModel is the target
// parent's model rotation as just retargeted, which is known since parents come first. This is
// the method described by Wicked Engine ("Animation Retargeting", 2022).
//
// The change is measured from each skeleton's own rest pose, so the two rest poses must be the
// same pose for the result to match. A source in a T-pose played on a target in an A-pose holds
// its arms as far from the T-pose as the source does, starting from the target's A-pose, and so
// lower than the source's. Correcting for that needs the rest poses matched by hand, which is
// what a retarget profile will be for.
//
// Translation
// -----------
// Joints keep the target's rest translations, which is what keeps the target's proportions: a
// long-armed character keeps its long arms. The exception is the top of the mapped hierarchy
// (mapped joints with no mapped ancestor: the hips, usually), which carries the character's
// movement up and down and side to side. Its movement away from its rest position is carried
// over, turned by C and scaled by how much taller the target's hips are than the source's
// (GetScale), so that a short character crouches by a short character's amount. Scale is not
// carried over; joints keep the target's rest scale.
//
// Root motion (the movement taken out of a clip into its root track, see RootMotion.h) is scaled
// the same way, so that a short character playing a tall one's walk covers a short stride rather
// than sliding its feet.
//
// Orientation
// -----------
// Two skeletons can both stand in a T-pose and still face different ways in their model spaces:
// one Y-up and facing +Z, another Z-up and facing -Y, as file formats and exporters disagree. C
// is the rotation from the source's model space to the target's, found from the rest poses: of
// the 24 rotations that map axes onto axes, the one that best lines the source's mapped joints up
// with the target's (see Retarget::GetOrientation). Only axis-aligned rotations are considered,
// since the differences come from axis conventions, and fitting an arbitrary rotation would also
// try to fit differences between the rest poses themselves, tilting the whole character to make
// up for an A-pose.
namespace Pikzel {

class Clip;

// A target joint with no source joint.
inline constexpr uint16_t NoSourceJoint = std::numeric_limits<uint16_t>::max();

// A joint name made comparable with other rigs' names for the same part of the body:
//  - anything up to the last ':' or '|' is dropped, as such prefixes are namespaces
//    ("mixamorig:Hips", "Armature|Hips");
//  - the rest is split into lower-case words at separators ('_', '-', '.', ' '), at changes from
//    lower to upper case ("LeftHand"), and between letters and digits ("Spine1"), and "left" or
//    "right" at either end of a word is split off ("lefthand");
//  - prefix words at the start ("DEF", "Bip", "mixamorig") are dropped, and so are numbers, which
//    number joints along a chain ("Spine1", "spine_02"), except that "Finger0" to "Finger4" name
//    the thumb to the little finger;
//  - "l", "left", "r" and "right" give the side, and "end", "leaf", "tip" and "nub" mark the tip
//    of a chain;
//  - the remaining words, run together, are looked up in a table of the names rigs use for each
//    part of the body ("upperarm", "forearm" and "arm" are all "arm"; "pelvis" is "hips"); a name
//    not in it is kept as it is.
// The result is the part's name followed by its side and "tip", if any: "arm left", "hips",
// "index right tip". Names of different parts still differ ("upperarm_twist_01_l" is
// "upperarmtwist left", not "arm left").
std::string NormalizeJointName(std::string_view name);

// The normalised name (see NormalizeJointName) of each of the skeleton's joints, with what only the
// whole skeleton can say: a prefix that every name shares, ending at a separator ("Knight_"), is
// dropped first, and a joint with no children at the end of a chain of joints named alike is
// marked as the chain's tip, as Mixamo's fourth finger joints are, though nothing in their names
// says so.
std::vector<std::string> NormalizeJointNames(const Skeleton& skeleton);

// How poses of one skeleton are carried over to another: the joint map, and the orientation and
// scale between them, worked out once for a pair of skeletons (see the top of this file). It does
// not refer to the skeletons, which are passed to each use, and does not change once made, so one
// can be shared by every character playing the source skeleton's clips on the target skeleton.
class Retarget {
public:
   // Retargets nothing.
   Retarget() = default;

   Retarget(const Skeleton& source, const Skeleton& target);

   uint32_t GetSourceJointCount() const;
   uint32_t GetTargetJointCount() const;

   // The source joint that drives each target joint, or NoSourceJoint.
   std::span<const uint16_t> GetSourceJoints() const;
   uint32_t GetMappedJointCount() const;

   // Whether each target joint's translation is carried over (see "Translation" above), rather
   // than kept at rest.
   bool IsTranslated(uint16_t targetJoint) const;

   // The rotation from the source's model space to the target's (see "Orientation" above).
   rtm::quatf GetOrientation() const;

   // How much bigger the target is than the source, by the height of its hips: the distance from
   // model space's origin, taken to be at the character's feet, of the first mapped joint well
   // away from it (so a "root" joint at the feet, above the hips, is passed over). 1 when there is
   // no such joint.
   float GetScale() const;

   // Whether anything is carried over: whether any joint is mapped.
   bool IsUsable() const;

private:
   uint32_t m_SourceJointCount = 0;
   std::vector<uint16_t> m_SourceJoints;
   std::vector<bool> m_IsTranslated;
   uint32_t m_MappedJointCount = 0;
   // Stored as floats rather than an rtm::quatf, whose alignment would pad the class.
   std::array<float, 4> m_Orientation = {0.0f, 0.0f, 0.0f, 1.0f};
   float m_Scale = 1.0f;
};

// Carries sourcePose, joint-local and one transform per source joint, over to targetPose,
// joint-local and one per target joint. scratch holds model space transforms, and is resized as
// needed, so that a caller retargeting every frame allocates only once.
void RetargetPose(const Retarget& retarget, const Skeleton& source, const Skeleton& target, std::span<const rtm::vqvf> sourcePose, std::span<rtm::vqvf> targetPose, std::vector<rtm::vqvf>& scratch);

// A movement of the character (a root motion delta, or a frame of a root track) in the source's
// model space, in the target's: turned by the orientation, its translation scaled.
rtm::vqvf RetargetRootMotion(const Retarget& retarget, const rtm::vqvf& motion);

// The clip, made for source, retargeted to target: each frame retargeted as RetargetPose does,
// and the root track as RetargetRootMotion does, with its events and timing unchanged. Target
// joints with no source joint are left unanimated, as are translation and scale except where
// RetargetPose carries them over; a track that does not change over the clip is stored once.
//
// An additive clip is added to the source's rest pose, retargeted, and made additive again
// against the target's rest pose (see MakeAdditiveClip). That is exact for a clip made additive
// against the rest pose, and close for one made against a frame of another clip.
//
// Retargeting a clip once, rather than each pose sampled from it, makes playing it cost no more
// than playing the target's own clips, and is what the asset compiler would do to bake clips for
// another character. Between frames, the result interpolates retargeted frames rather than
// retargeting interpolated ones, which differs by an amount too small to see at clip frame rates.
//
// Throws std::invalid_argument if the clip, the skeletons and the retarget do not agree about
// how many joints each skeleton has.
Clip RetargetClip(const Clip& clip, const Retarget& retarget, const Skeleton& source, const Skeleton& target);

// The skeleton that names of joints outside a skeleton's own data are written against (an
// animation graph's IK nodes, a bone mask's weights), with the Retarget from it to the skeleton
// they are being resolved on, for when the two differ. Empty when they do not, or the reference is
// not known: names are then only found as they are.
struct ReferenceSkeleton {
   const Skeleton* skeleton = nullptr;
   const Retarget* retarget = nullptr;
};

// The joint of target that name means: the joint of that name, if target has one, or else, given a
// reference skeleton, the target joint that the reference's joint of that name maps to. So an IK
// node written against a Mixamo rig's "mixamorig:LeftForeArm" finds an Unreal rig's "lowerarm_l".
// Names alone could not do that, as the upper and lower joints of a limb have the same normalised
// name (see NormalizeJointName): the joint map tells them apart by their order along the limb.
std::optional<uint16_t> FindRetargetedJoint(std::string_view name, const Skeleton& target, const ReferenceSkeleton& reference);

// Something attached to a joint, carried from one skeleton to another: a sword moved from one
// character's hand to another's (see Scene/Components/Socket.h).
struct RetargetedAttachment {
   uint16_t joint = 0;
   // The offset from the joint, in its space: the attached thing's transform is the offset, then
   // the joint's.
   rtm::vqvf offset;
};

// Where something attached to sourceJoint of source, at offset, goes on target, through the
// Retarget from one to the other. Nothing if neither the joint nor any of its ancestors is mapped.
//
// The joint is the target joint that sourceJoint maps to, or, for one that is not mapped (a twist
// joint, a prop joint), the one its nearest mapped ancestor maps to. The offset is not kept as it
// is, because what it means depends on the joint's axes, and rigs orient their joints differently:
// a sword along the +Y axis of one rig's hand would point out of the palm of another's. Instead the
// attachment keeps its place relative to the character in the rest pose, its distance from the
// joint scaled with the character (see Retarget::GetScale), and swung as the bone leading to the
// joint is swung between the two rest poses. That last part is for rest poses that differ (a T-pose
// and an A-pose): a sword held along the forearm then stays along the forearm, rather than keeping
// its direction in model space while the arm points elsewhere. The attachment's own scale is kept.
std::optional<RetargetedAttachment> RetargetAttachment(const Retarget& retarget, const Skeleton& source, const Skeleton& target, uint16_t sourceJoint, const rtm::vqvf& offset);

}
