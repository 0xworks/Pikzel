#pragma once

#include "Pikzel/Animation/Skeleton.h"

#include <rtm/types.h>

#include <span>

// Mirroring: playing a clip as its mirror image, left for right.
//
// A vault authored with the right hand on the obstacle serves a character that arrives on the
// other foot too, if it can be played with the left hand instead. Mirroring makes the second
// clip from the first as it plays, rather than authoring (or importing) both.
//
// The mirror is in the character's own space (model space): the plane x = 0, with left and right
// along x, as glTF characters stand (facing +z, up +y). Two things change:
//
//  - The pose. Each joint takes the movement of its mirror partner, reflected: the left hand does
//    what the right hand did, the other way round across the body, and a joint on the middle
//    line (the spine) does what it did itself, reflected. Partners are found by name when the
//    skeleton is made (see Skeleton::GetMirrorJoints).
//  - The root motion. A step that went right goes left, and a turn to the right turns left.
//
// How a pose is reflected
// -----------------------
// Reflecting a joint's transform outright (negating x) would give a left-handed frame, which
// is not a rotation. Nor can a left joint simply take its partner's local rotation: the two
// joints' own axes are rarely mirror images of each other, as rigs are built with the bones'
// axes chosen for convenience (often the same way round on both sides, or turned 180°).
//
// What is a mirror image is how far each joint has moved from the rest pose. In model space, a
// joint's rotation is its rest rotation followed by a change, d = inverse(rest) * pose (applied
// left first, as everywhere in rtm). Reflecting that change across the plane gives another
// rotation: for a quaternion (x, y, z, w), (x, -y, -z, w), since a rotation's axis is reflected
// as a pseudovector. The partner then takes its own rest rotation, followed by the reflected
// change. Positions are reflected as points: the partner's rest position plus the reflected
// change in position. Then the mirrored model-space pose is taken back to joint-local space.
//
// This is exact when the rest pose is itself symmetric, which a rig authored for one body
// usually is, and degrades gracefully when it is not quite: the change is mirrored, not the
// rest. Scale is kept as the joint's own, unmirrored.
//
// Additive poses
// --------------
// An additive pose holds differences, not a pose (see "Additive poses" in Blend.h), so it cannot
// be mirrored as one: its identity joints would be read as joints turned away from their rest.
// It is added to the rest pose, which makes it a pose, mirrored as above, and the rest pose
// taken out again. A lean to the left becomes a lean to the right, whatever it is later added
// to, as long as the rest pose is symmetric.
namespace Pikzel {

// A step of root motion, or any transform in model space, reflected across the plane x = 0.
rtm::vqvf MirrorTransform(const rtm::vqvf& transform);

// Mirrors a joint-local pose of skeleton in place (see above). scratch must hold two transforms
// per joint, and is overwritten.
void MirrorPose(const Skeleton& skeleton, std::span<rtm::vqvf> pose, std::span<rtm::vqvf> scratch);

// The mirror image of a model-space pose of skeleton, the step of MirrorPose that does the
// mirroring, for a pose already in model space (as a SkeletonPose holds it). Each joint takes its
// partner's scale. model and mirrored must not overlap.
void MirrorModelPose(const Skeleton& skeleton, std::span<const rtm::vqvf> model, std::span<rtm::vqvf> mirrored);

// Mirrors an additive pose of skeleton in place (see above). scratch is as for MirrorPose.
void MirrorAdditivePose(const Skeleton& skeleton, std::span<rtm::vqvf> pose, std::span<rtm::vqvf> scratch);

}
