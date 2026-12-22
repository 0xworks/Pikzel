#pragma once

#include "Pikzel/Animation/BoneMask.h"
#include "Pikzel/Asset/AssetId.h"

#include <filesystem>
#include <string>
#include <string_view>

// Bone mask files (.pkmask): the source of a bone mask asset (see Animation/BoneMask.h),
// authored in the editor and kept in the project's Assets folder like any other source:
//
//    {
//       "format": "Pikzel Bone Mask",
//       "version": 1,
//       "skeleton": "3fa2c0ffee0123456789abcdef0123e1",
//       "weights": {
//          "Spine": 0.3,
//          "Spine1": 0.6,
//          "Spine2": 1.0,
//          "LeftShoulder": 1.0
//       }
//    }
//
// The skeleton is the one the mask was authored against: the editor lists its joints to give
// them weights. The mask itself refers to joints by name (see BoneMask.h), so it is not limited
// to that skeleton. Weights are kept only for joints that have one, in the order of the
// joints' names, so that a mask changed in the editor changes as few lines as possible.
//
// JSON, like scenes, graphs and .meta files, so that a mask can be read and merged in version
// control. The asset compiler checks it and copies it into a compiled BoneMaskAsset.
namespace Pikzel {

inline constexpr std::string_view BoneMaskFileExtension = ".pkmask";

struct BoneMaskSource {
   // The skeleton the mask is authored against. Null for none chosen yet.
   AssetId skeleton;
   BoneMask mask;

   bool operator==(const BoneMaskSource&) const = default;
};

// The text of a bone mask file holding source.
std::string WriteBoneMaskSource(const BoneMaskSource& source);

// Reads a bone mask file's text. Throws std::runtime_error if it is not a bone mask file of a
// version this engine reads, or a weight is not a number from 0 to 1.
BoneMaskSource ParseBoneMaskSource(std::string_view text);

// Reads and writes bone mask files. Both throw std::runtime_error, naming the file, if it
// cannot be read (or parsed) or written.
BoneMaskSource LoadBoneMaskSource(const std::filesystem::path& path);
void SaveBoneMaskSource(const std::filesystem::path& path, const BoneMaskSource& source);

}
