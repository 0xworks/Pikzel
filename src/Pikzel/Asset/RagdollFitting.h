#pragma once

#include "Pikzel/Physics/RagdollDefinition.h"

#include <span>

// Making a ragdoll from a skeleton and the meshes skinned to it, as a starting point for a designer
// to adjust in the editor: writing one by hand, a dozen shapes and joint frames in each joint's
// own space, is slow and error-prone.
//
// It lives in Asset, beside the ragdoll file it fills, because it needs all of a skeleton
// (Animation), skinned meshes (MeshAsset, here) and the ragdoll definition (Physics), and Asset
// already depends on each. Physics must not know skeletons or meshes, and Animation must not know
// meshes or physics, so neither of those could hold it. It needs no GPU, like the rest of Asset,
// so the editor and tests can call it.
//
// The fit, in five steps:
//
//  1. Choose the joints by their normalised names (NormalizeJointNames, from retargeting, which
//     makes different rigs' names agree): the hips; the first and last spine joints (a lower and
//     an upper spine); the neck, or the head if there is no neck; and the first two joints of each
//     arm and leg chain (upper and lower limb). Joints without a body ride with the nearest body
//     above them: the spine joints between the two spine bodies, the shoulders (clavicles) with
//     the upper spine, the head with the neck, the hands and feet, fingers and toes with the lower
//     limbs. Only joints below the hips are considered, so every bone's parent is an ancestor.
//
//  2. Fit a capsule to each body, from the bind-pose vertices that the body moves most: each
//     vertex goes to the body of the joint with its largest skin weight. Limbs and the neck run
//     along the line from the joint towards the next joint down the limb. The pelvis and spine run
//     across the body, left to right, as in Box3D's ragdoll sample, since a torso is wider than it
//     is deep, and a capsule standing up the spine would have to be as deep as the torso is wide.
//     The line is moved to the vertices' centre, its ends are set from how far they reach along
//     it, and its radius takes in 90% of them: a few stray vertices (a hand on a forearm, a foot
//     on a shin) should not make the whole limb fat. A body with no vertices gets a thin capsule
//     along its bone.
//
//  3. Give each joint default limits by its role, from Box3D's sample where its numbers carry
//     over: ball joints for the spine, neck, shoulders and hips; hinges for elbows and knees, with
//     the axle across the limb so that a positive angle bends it the natural way (a knee
//     backwards, an elbow forwards), and ranges from straight to fully bent, measured from however
//     bent the limb is in the bind pose. Box3D's cone is at most 90 degrees, less than a shoulder
//     swings, so the shoulder's cone is aimed out, forwards and a little down, between the arm's
//     extremes, and the hip's down and forwards (RagdollJoint::coneAxis).
//
//  4. Give each joint a relaxed rotation: hinges a bend (knees about 50 degrees, elbows about
//     30), ball joints their bind pose. Rest poses differ from rig to rig, so these are rough; the
//     editor sets better ones from a pose.
//
//  5. Give each body a density that makes its mass a real person's. The capsules' volumes are no
//     guide to mass: they overlap, and one that takes in a foot is far fatter than the shin. At
//     water's density an average adult came to 177 kg, with shins of 29 kg hanging from thighs of
//     11, which swing like clubs. So the whole body's mass is found from its height, and shared out by
//     each part's typical share of a person's. The capsules themselves are left alone. A rig
//     missing any of the usual bodies keeps water's density, as its height or shares would be wrong.
//
// Fitting again
// -------------
// A designer adds bones the fit does not make, a hand or a foot, and marks bones as self colliding.
// Given the ragdoll's existing bones, the fit keeps both:
//
//  - A bone that the fit makes is made afresh, but keeps its isSelfColliding and muscleStrength.
//
//  - Any other bone is kept as it is, density included, and hangs from the nearest bone above it. The
//    fitted bone it hangs from gives up that part of the body: its shape is fitted without the
//    vertices the kept bone and the joints below it move, and a limb's or the neck's stops at the kept
//    bone's joint, or the first of them if there are several. So with no foot bone the shin takes in
//    the foot, and with one it stops at the ankle. A kept bone partway along a limb, such as a twist
//    bone, is no different: the fitted bone stops there, and the kept one's shape is taken to cover
//    the rest. The kept bone's mass comes out of the fitted bone's too, so the limb still weighs what
//    a person's does.
//
//  - A bone whose joint is not in the skeleton, or not below its hips, has nothing to hang from, and
//    is left out.
//
// Everything else about a bone that the fit makes is the fit's: its shape, density, limits and relaxed
// rotation (but see KeepRelaxedPose in Scene/RagdollSystem.h).
//
// The character's up, left and forward directions are worked out from the skeleton: up from the
// hips towards the neck or head, left from the right leg (or arm) to the left one, and forward
// from those two. So the fit does not depend on which way the model faces, or its rest pose, T or
// A, as long as the limbs are named.
namespace Pikzel {

class Skeleton;
struct MeshAsset;

// A ragdoll for skeleton, fitted to the meshes, which must be skinned to it (their MeshSkin's
// joints index skeleton's joints). Unskinned meshes, and null entries, are ignored, as are joints
// the meshes do not use: their bodies get capsules along their bones. Throws std::runtime_error
// if the skeleton has no joint that normalises to "hips": the root a ragdoll is built from. existing
// are the bones of the ragdoll being fitted again, if there is one (see "Fitting again" above). Throws
// std::invalid_argument, naming the bone, if one that is kept is not valid (see CheckRagdollDefinition).
RagdollDefinition FitRagdoll(const Skeleton& skeleton, std::span<const MeshAsset* const> meshes, std::span<const RagdollBone> existing = {});

}
