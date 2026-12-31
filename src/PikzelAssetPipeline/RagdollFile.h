#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Physics/RagdollDefinition.h"

#include <filesystem>
#include <string>
#include <string_view>

// Ragdoll files (.pkragdoll): the source of a ragdoll asset (see Physics/RagdollDefinition.h),
// made from a skeleton in the editor, adjusted there, and kept in the project's Assets folder
// like any other source:
//
//    {
//       "format": "Pikzel Ragdoll",
//       "version": 2,
//       "skeleton": "3fa2c0ffee0123456789abcdef0123e1",
//       "jointFriction": 5.0,
//       "relaxedHertz": 0.5,
//       "relaxedDampingRatio": 1.0,
//       "limitFriction": 20.0,
//       "softLimitAngle": 0.25,
//       "muscleHertz": 30.0,
//       "muscleDampingRatio": 1.0,
//       "bones": [
//          {"name": "Hips", "shape": "capsule", "center": [0, 0.05, 0], "axis": [1, 0, 0],
//           "radius": 0.12, "halfLength": 0.08, "density": 1000},
//          {"name": "LeftUpLeg", "parent": "Hips", "shape": "capsule", ...,
//           "constraint": {"kind": "ball", "axis": [0, -1, 0], "coneAngle": 0.8,
//                          "coneAxis": [0, -0.7071, 0.7071], "lowerTwist": -0.3, "upperTwist": 0.3}},
//          {"name": "LeftLeg", "parent": "LeftUpLeg", ...,
//           "constraint": {"kind": "hinge", "axis": [1, 0, 0], "lowerAngle": 0, "upperAngle": 2.4},
//           "relaxedRotation": [0.4226, 0, 0, 0.9063], "muscleStrength": 0.5}
//       ]
//    }
//
// A bone's "name" is its joint's. Each shape writes only its own fields: a capsule its axis,
// radius and halfLength, a sphere its radius, a box its halfExtents and rotation (x, y, z, w).
// A field left out takes its default (see RagdollDefinition.h), and an axis or rotation that is
// not of unit length is normalised, so that a file can be written by hand. The root bone has no
// parent, constraint or relaxed rotation; every other bone has a parent and a constraint. A cone
// axis is written only for a cone moved off the bone's axis, and a relaxed rotation only when it is
// not the bind pose, and a muscle strength only when it is not 1. The relaxed spring and soft limit
// fields came after the first files were written, still in version 1: their defaults turn both off,
// so a file without them means what it did. Version 1 had other names for the muscles' fields
// ("poweredHertz", "poweredDampingRatio" and "poweredStrength"), which are still read.
//
// The skeleton is the one the ragdoll was made from and is edited against, as for a bone mask.
// The ragdoll itself names its joints, so it suits any skeleton with joints of those names. Bones
// keep their order, parents first, so that a ragdoll changed in the editor changes as few lines
// as possible.
//
// JSON, like scenes, graphs and bone masks, so that a ragdoll can be read and merged in version
// control. The asset compiler checks it (CheckRagdollDefinition) and copies it into a compiled
// RagdollAsset. Its joints can only be checked against a skeleton once one is at hand, which is
// when the RagdollSystem uses it.
namespace Pikzel {

inline constexpr std::string_view RagdollFileExtension = ".pkragdoll";

struct RagdollSource {
   // The skeleton the ragdoll is made from. Null for none chosen yet.
   AssetId skeleton;
   RagdollDefinition ragdoll;

   bool operator==(const RagdollSource&) const = default;
};

// The text of a ragdoll file holding source.
std::string WriteRagdollSource(const RagdollSource& source);

// Reads a ragdoll file's text. Throws std::runtime_error if it is not a ragdoll file of a version
// this engine reads, a field has the wrong type, or the ragdoll fails CheckRagdollDefinition.
RagdollSource ParseRagdollSource(std::string_view text);

// Reads and writes ragdoll files. Both throw std::runtime_error, naming the file, if it cannot be
// read (or parsed) or written.
RagdollSource LoadRagdollSource(const std::filesystem::path& path);
void SaveRagdollSource(const std::filesystem::path& path, const RagdollSource& source);

}
