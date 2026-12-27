#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/MotionWarping.h"
#include "Pikzel/Core/Assert.h"

#include <rtm/matrix3x3f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <map>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace Pikzel {

namespace {

bool
IsSeparator(const char c) {
   return c == '_' || c == '-' || c == '.' || c == ' ';
}


bool
IsDigit(const char c) {
   return std::isdigit(static_cast<unsigned char>(c)) != 0;
}


bool
IsUpper(const char c) {
   return std::isupper(static_cast<unsigned char>(c)) != 0;
}


bool
IsLower(const char c) {
   return std::islower(static_cast<unsigned char>(c)) != 0;
}


// The 24 rotations that take axes to axes, as rotation matrices whose rows are where the x, y and
// z axes go (row vectors, as everywhere): each row is a different axis, positive or negative, and
// the three make a right-handed frame. The identity comes first.
std::vector<std::array<std::array<float, 3>, 3>>
MakeAxisRotations() {
   std::vector<std::array<std::array<float, 3>, 3>> rotations;
   std::array<int, 3> axes = {0, 1, 2};
   do {
      for (int signs = 0; signs < 8; ++signs) {
         std::array<std::array<float, 3>, 3> rows{};
         for (int row = 0; row < 3; ++row) {
            rows[row][axes[row]] = (signs & (1 << row)) != 0 ? -1.0f : 1.0f;
         }
         // Right-handed: z = x × y.
         const auto& x = rows[0];
         const auto& y = rows[1];
         const std::array<float, 3> cross = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
         if (cross == rows[2]) {
            rotations.push_back(rows);
         }
      }
   } while (std::ranges::next_permutation(axes).found);
   return rotations;
}


// Of the rotations that take axes to axes, the one that best turns the source points onto the
// target points (matched by index), each set about its own centroid: the one for which
// Σ (C aᵢ) · bᵢ is largest. That is the rotation that least-squares fitting (Kabsch's or Horn's
// method) would find, restricted to the 24 candidates, and like it, is not affected by the two
// sets being of different sizes. Identity unless another candidate does strictly better.
rtm::quatf
FindAxisRotation(const std::span<const rtm::vector4f> source, const std::span<const rtm::vector4f> target) {
   PKZL_CORE_ASSERT(source.size() == target.size());
   // With fewer than three points, there is no telling which way the skeleton faces.
   if (source.size() < 3) {
      return rtm::quat_identity();
   }
   rtm::vector4f sourceCentre = rtm::vector_zero();
   rtm::vector4f targetCentre = rtm::vector_zero();
   for (std::size_t i = 0; i < source.size(); ++i) {
      sourceCentre = rtm::vector_add(sourceCentre, source[i]);
      targetCentre = rtm::vector_add(targetCentre, target[i]);
   }
   const float inverseCount = 1.0f / static_cast<float>(source.size());
   sourceCentre = rtm::vector_mul(sourceCentre, inverseCount);
   targetCentre = rtm::vector_mul(targetCentre, inverseCount);

   // Σ aᵢ bᵢᵀ: the score of a rotation is Σ over its rows r of row r · (column r of this), and
   // each row picks out one entry of it, positive or negative.
   std::array<std::array<float, 3>, 3> correlation{};
   for (std::size_t i = 0; i < source.size(); ++i) {
      const rtm::vector4f a = rtm::vector_sub(source[i], sourceCentre);
      const rtm::vector4f b = rtm::vector_sub(target[i], targetCentre);
      const std::array<float, 3> av = {rtm::vector_get_x(a), rtm::vector_get_y(a), rtm::vector_get_z(a)};
      const std::array<float, 3> bv = {rtm::vector_get_x(b), rtm::vector_get_y(b), rtm::vector_get_z(b)};
      for (int row = 0; row < 3; ++row) {
         for (int column = 0; column < 3; ++column) {
            correlation[row][column] += av[row] * bv[column];
         }
      }
   }

   static const std::vector<std::array<std::array<float, 3>, 3>> s_Candidates = MakeAxisRotations();
   const auto score = [&](const std::array<std::array<float, 3>, 3>& rows) {
      float total = 0.0f;
      for (int row = 0; row < 3; ++row) {
         for (int column = 0; column < 3; ++column) {
            total += rows[row][column] * correlation[row][column];
         }
      }
      return total;
   };
   const std::array<std::array<float, 3>, 3>* best = &s_Candidates.front();
   float bestScore = score(*best);
   for (const auto& candidate : s_Candidates) {
      // A margin, so that two skeletons alike in all but noise keep the identity.
      if (const float candidateScore = score(candidate); candidateScore > bestScore + 1e-6f * std::abs(bestScore)) {
         best = &candidate;
         bestScore = candidateScore;
      }
   }
   const auto row = [&](const int i) {
      return rtm::vector_set((*best)[i][0], (*best)[i][1], (*best)[i][2], 0.0f);
   };
   return rtm::quat_normalize(rtm::quat_from_matrix(rtm::matrix_set(row(0), row(1), row(2))));
}


// The rotation D in the source's model space, seen from the target's: C⁻¹ D C, applied left to
// right (into the source's space, D, back out).
rtm::quatf
ChangeSpace(const rtm::quatf& rotation, const rtm::quatf& orientation) {
   return rtm::quat_mul(rtm::quat_mul(rtm::quat_conjugate(orientation), rotation), orientation);
}


// The shortest rotation that turns direction from onto direction to, neither of which need be of
// unit length. The identity if either is too short to have a direction.
rtm::quatf
RotationBetween(const rtm::vector4f& from, const rtm::vector4f& to) {
   constexpr float minLength = 1e-6f;
   const float fromLength = rtm::vector_length3(from);
   const float toLength = rtm::vector_length3(to);
   if (fromLength < minLength || toLength < minLength) {
      return rtm::quat_identity();
   }
   const rtm::vector4f a = rtm::vector_div(from, rtm::vector_set(fromLength));
   const rtm::vector4f b = rtm::vector_div(to, rtm::vector_set(toLength));
   const float cosine = rtm::vector_dot3(a, b);
   if (cosine < -0.9999f) {
      // Opposite directions: half a turn, about any axis perpendicular to them.
      rtm::vector4f axis = rtm::vector_cross3(a, rtm::vector_set(1.0f, 0.0f, 0.0f));
      if (const float axisLength = rtm::vector_length3(axis); axisLength < 1e-3f) {
         axis = rtm::vector_cross3(a, rtm::vector_set(0.0f, 1.0f, 0.0f));
      }
      return rtm::quat_from_axis_angle(rtm::vector_normalize3(axis), std::numbers::pi_v<float>);
   }
   // (a × b, 1 + a · b) is the rotation by twice the angle between them, halved by normalising.
   const rtm::vector4f axis = rtm::vector_cross3(a, b);
   return rtm::quat_normalize(rtm::quat_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), 1.0f + cosine));
}


// Words that start a name without saying which joint it is: exporters' and rigs' prefixes
// ("DEF-Spine" in Blender's Rigify, "Bip01 L Thigh" in 3ds Max's Biped, "mixamorig_Hips" where
// an exporter has replaced the colon). Only dropped from the start of a name.
bool
IsPrefixWord(const std::string_view word) {
   return word == "def" || word == "bip" || word == "sec" || word == "adj" || word == "mixamorig";
}


// Words that mark the end joint of a chain: a tip, that nothing is usually bound to.
bool
IsTipWord(const std::string_view word) {
   return word == "end" || word == "leaf" || word == "tip" || word == "nub";
}


// The canonical name of each part of the body, for every name rigs are known to use for it,
// written as the name's words run together ("UpperArm", "upper_arm" and "upperarm" are all
// "upperarm"). Matching whole names, rather than looking for "arm" inside a name,
// keeps "upperarm_twist_01_l" (a twist joint, which follows the arm but is not part of the chain)
// and "kneeIK.l" (an IK control) from being taken for the joints they are named after.
//
// The upper and lower joints of a limb have the same canonical name ("arm", "leg"): they are told
// apart by their order in the chain (see "Joint map" in Retarget.h), since no two naming schemes
// agree on what to call them. Add names here as rigs that need them come along.
const std::unordered_map<std::string_view, std::string_view>&
GetJointSynonyms() {
   static const std::unordered_map<std::string_view, std::string_view> s_Synonyms = [] {
      const std::vector<std::pair<std::string_view, std::vector<std::string_view>>> groups = {
         {"hips", {"hips", "hip", "pelvis"}},
         {"spine", {"spine", "chest", "upperchest", "torso", "abdomen", "stomach"}},
         {"neck", {"neck"}},
         {"head", {"head"}},
         {"shoulder", {"shoulder", "clavicle", "clav", "collar", "collarbone"}},
         {"arm", {"arm", "upperarm", "uparm", "forearm", "lowerarm", "lowarm", "elbow"}},
         {"hand", {"hand", "wrist", "palm"}},
         {"leg", {"leg", "upleg", "upperleg", "thigh", "lowerleg", "lowleg", "calf", "shin", "knee"}},
         {"foot", {"foot", "ankle", "heel"}},
         {"toe", {"toe", "toes", "toebase", "ball"}},
         {"thumb", {"thumb", "handthumb", "thumbfinger", "fingerthumb", "fthumb"}},
         {"index", {"index", "handindex", "indexfinger", "fingerindex", "findex"}},
         {"middle", {"middle", "handmiddle", "middlefinger", "fingermiddle", "fmiddle"}},
         {"ring", {"ring", "handring", "ringfinger", "fingerring", "fring"}},
         {"pinky", {"pinky", "little", "handpinky", "handlittle", "pinkyfinger", "littlefinger", "fingerpinky", "fpinky"}},
      };
      std::unordered_map<std::string_view, std::string_view> synonyms;
      for (const auto& [canonical, names] : groups) {
         for (const std::string_view name : names) {
            synonyms.emplace(name, canonical);
         }
      }
      return synonyms;
   }();
   return s_Synonyms;
}


// A name split into lower-case words, at separators, at changes from lower to upper case
// ("LeftHand"), at a capital followed by a small letter after other capitals ("IKFoot" is "IK",
// "Foot"), and between letters and digits ("Spine1").
std::vector<std::string>
SplitWords(const std::string_view name) {
   std::vector<std::string> words;
   std::string word;
   for (std::size_t i = 0; i < name.size(); ++i) {
      const char c = name[i];
      if (IsSeparator(c)) {
         if (!word.empty()) {
            words.push_back(std::move(word));
            word.clear();
         }
         continue;
      }
      if (!word.empty()) {
         const char previous = name[i - 1];
         const bool isCaseChange = IsUpper(c) && (IsLower(previous) || (IsUpper(previous) && i + 1 < name.size() && IsLower(name[i + 1])));
         const bool isDigitChange = IsDigit(c) != IsDigit(previous);
         if (isCaseChange || isDigitChange) {
            words.push_back(std::move(word));
            word.clear();
         }
      }
      word.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
   }
   if (!word.empty()) {
      words.push_back(std::move(word));
   }
   return words;
}


// Which side a word says, if it is a side.
std::string_view
FindSide(const std::string_view word) {
   if (word == "l" || word == "left") {
      return "left";
   }
   if (word == "r" || word == "right") {
      return "right";
   }
   return {};
}


// A canonical name split into its parts, so that a skeleton can mark more of its joints as tips
// (see NormalizeJointNames) before they are put back together.
struct JointNameParts {
   std::string base;
   std::string_view side;
   bool isTip = false;
};


JointNameParts
SplitJointName(std::string_view name) {
   if (const std::size_t prefixEnd = name.find_last_of(":|"); prefixEnd != std::string_view::npos) {
      name = name.substr(prefixEnd + 1);
   }
   std::vector<std::string> words = SplitWords(name);

   // A side written into a word with no case change to split it at ("lefthand", "handright").
   std::vector<std::string> separated;
   for (std::string& word : words) {
      bool isSplit = false;
      for (const std::string_view side : {std::string_view("left"), std::string_view("right")}) {
         if (word.size() > side.size() && word.starts_with(side)) {
            separated.emplace_back(side);
            separated.push_back(word.substr(side.size()));
            isSplit = true;
         } else if (word.size() > side.size() && word.ends_with(side)) {
            separated.push_back(word.substr(0, word.size() - side.size()));
            separated.emplace_back(side);
            isSplit = true;
         }
         if (isSplit) {
            break;
         }
      }
      if (!isSplit) {
         separated.push_back(std::move(word));
      }
   }

   JointNameParts parts;
   std::string compound;
   bool isStart = true;
   for (std::size_t i = 0; i < separated.size(); ++i) {
      const std::string& word = separated[i];
      const bool isNumber = IsDigit(word.front());
      // Prefixes are dropped from the start only, along with numbers among them ("Bip01").
      if (isStart && (IsPrefixWord(word) || isNumber)) {
         continue;
      }
      isStart = false;
      if (const std::string_view side = FindSide(word); !side.empty()) {
         parts.side = side;
      } else if (IsTipWord(word)) {
         parts.isTip = true;
      } else if (word == "finger" && i + 1 < separated.size() && IsDigit(separated[i + 1].front())) {
         // Numbered fingers, from the thumb ("Finger0") to the little finger ("Finger4"), as in 3ds
         // Max's Biped. Its later segments add a digit ("Finger01", "Finger02" for the thumb), so the
         // first digit is the finger, and the segments are told apart by their order in the chain.
         constexpr std::array<std::string_view, 5> fingers = {"thumb", "index", "middle", "ring", "pinky"};
         const int finger = separated[i + 1].front() - '0';
         compound += finger < static_cast<int>(fingers.size()) ? fingers[finger] : std::string_view("finger");
         ++i;
      } else if (!isNumber) {
         // Numbers number joints along a chain ("Spine1", "spine_02"), which the chain's order
         // does instead.
         compound += word;
      }
   }
   const auto& synonyms = GetJointSynonyms();
   const auto synonym = synonyms.find(compound);
   parts.base = synonym != synonyms.end() ? std::string(synonym->second) : compound;
   return parts;
}


std::string
JoinJointName(const JointNameParts& parts) {
   std::string name = parts.base;
   if (!parts.side.empty()) {
      name += ' ';
      name += parts.side;
   }
   if (parts.isTip) {
      name += " tip";
   }
   return name;
}


// Pairs the joints of two chains of the same name, each in joint order (from the root outwards,
// since parents come first): each joint of the shorter chain with one of the longer, the first
// with the first, the last with the last, and those between spread evenly. A rig with three spine
// joints and one with two then pair the bottom and top of the spine, and the middle joint of the
// three, left out, has its turn carried by the top one, since rotations are carried over in
// model space (see "Rotation" in Retarget.h). A joint of one chain pairs with the first of the
// other.
void
PairChains(const std::vector<uint16_t>& sourceChain, const std::vector<uint16_t>& targetChain, std::vector<uint16_t>& sourceJoints) {
   const bool isSourceShorter = sourceChain.size() < targetChain.size();
   const std::vector<uint16_t>& shorter = isSourceShorter ? sourceChain : targetChain;
   const std::vector<uint16_t>& longer = isSourceShorter ? targetChain : sourceChain;
   for (std::size_t k = 0; k < shorter.size(); ++k) {
      const std::size_t l = shorter.size() == 1 ? 0 : (k * (longer.size() - 1) + (shorter.size() - 1) / 2) / (shorter.size() - 1);
      const uint16_t source = isSourceShorter ? shorter[k] : longer[l];
      const uint16_t target = isSourceShorter ? longer[l] : shorter[k];
      sourceJoints[target] = source;
   }
}


// Appends a track holding values (one per frame) to array, or just the first if they are all the
// same, as isSame judges.
template<typename T, typename Get, typename IsSame>
ClipTrack
AddTrack(std::vector<T>& array, const uint32_t frameCount, Get get, IsSame isSame) {
   ClipTrack track{.first = static_cast<uint32_t>(array.size()), .count = 1};
   const T first = get(0);
   array.push_back(first);
   for (uint32_t frame = 1; frame < frameCount; ++frame) {
      if (!isSame(get(frame), first)) {
         track.count = frameCount;
         break;
      }
   }
   for (uint32_t frame = 1; frame < track.count; ++frame) {
      array.push_back(get(frame));
   }
   return track;
}

}


std::string
NormalizeJointName(const std::string_view name) {
   return JoinJointName(SplitJointName(name));
}


std::vector<std::string>
NormalizeJointNames(const Skeleton& skeleton) {
   const std::span<const std::string> names = skeleton.GetJointNames();
   const std::span<const uint16_t> parents = skeleton.GetParents();

   // A prefix every joint's name shares, such as a character's name ("Knight_Hips"), ending at a
   // separator so that it is a whole word: a skeleton of "Hand" and "HandTip" shares no prefix.
   // A "root" joint is left out, as rigs often add one to otherwise prefixed names.
   std::string_view common;
   bool isFirst = true;
   for (const std::string& name : names) {
      if (name == "root") {
         continue;
      }
      if (isFirst) {
         common = name;
         isFirst = false;
         continue;
      }
      std::size_t length = 0;
      while (length < common.size() && length < name.size() && common[length] == name[length]) {
         ++length;
      }
      common = common.substr(0, length);
   }
   while (!common.empty() && !IsSeparator(common.back())) {
      common.remove_suffix(1);
   }
   if (names.size() < 3) {
      common = {};
   }

   std::vector<JointNameParts> parts;
   parts.reserve(names.size());
   for (const std::string& name : names) {
      const bool hasPrefix = !common.empty() && name.starts_with(common) && name != "root";
      parts.push_back(SplitJointName(hasPrefix ? std::string_view(name).substr(common.size()) : std::string_view(name)));
   }

   // A joint with no children at the end of a chain of joints named alike is its tip, whatever its
   // name says: Mixamo's "LeftHandIndex4" is the end of the index finger, as Unreal's
   // "index_04_leaf_l" is. Marking it so leaves the finger joints that bend to pair with each other.
   std::vector<bool> hasChildren(names.size(), false);
   for (const uint16_t parent : parents) {
      if (parent != NoParent) {
         hasChildren[parent] = true;
      }
   }
   for (std::size_t i = 0; i < names.size(); ++i) {
      const uint16_t parent = parents[i];
      if (!hasChildren[i] && parent != NoParent && !parts[parent].isTip && parts[parent].base == parts[i].base && parts[parent].side == parts[i].side) {
         parts[i].isTip = true;
      }
   }

   std::vector<std::string> normalized;
   normalized.reserve(names.size());
   for (const JointNameParts& part : parts) {
      normalized.push_back(JoinJointName(part));
   }
   return normalized;
}


Retarget::Retarget(const Skeleton& source, const Skeleton& target)
: m_SourceJointCount(source.GetJointCount())
, m_SourceJoints(target.GetJointCount(), NoSourceJoint)
, m_IsTranslated(target.GetJointCount(), false) {
   // Exact names first, so that skeletons of one rig pair every joint with its namesake, then
   // normalised names, with joints named alike paired as chains (see "Joint map" in Retarget.h).
   //
   // A joint named "root" is never paired: rigs add one to stand the skeleton on the ground or to
   // carry root motion, and pairing it would make it the top of the mapped hierarchy instead of
   // the hips, whose movement would then not be carried over.
   const std::vector<std::string> sourceNormalized = NormalizeJointNames(source);
   const std::vector<std::string> targetNormalized = NormalizeJointNames(target);
   std::vector<bool> isSourceUsed(source.GetJointCount(), false);
   const std::span<const std::string> sourceNames = source.GetJointNames();
   const std::span<const std::string> targetNames = target.GetJointNames();
   std::unordered_map<std::string_view, uint16_t> exact;
   for (std::size_t i = sourceNames.size(); i-- > 0;) {
      if (sourceNormalized[i] != "root") {
         exact[sourceNames[i]] = static_cast<uint16_t>(i);
      }
   }
   for (std::size_t t = 0; t < targetNames.size(); ++t) {
      if (const auto found = exact.find(targetNames[t]); found != exact.end() && !isSourceUsed[found->second]) {
         m_SourceJoints[t] = found->second;
         isSourceUsed[found->second] = true;
      }
   }

   // The joints of each normalised name not yet paired, in joint order.
   const auto gatherChains = [](const std::vector<std::string>& names, const auto& isFree) {
      std::map<std::string_view, std::vector<uint16_t>> chains;
      for (std::size_t i = 0; i < names.size(); ++i) {
         if (isFree(i) && !names[i].empty() && names[i] != "root") {
            chains[names[i]].push_back(static_cast<uint16_t>(i));
         }
      }
      return chains;
   };
   const auto sourceChains = gatherChains(sourceNormalized, [&](const std::size_t i) {
      return !isSourceUsed[i];
   });
   const auto targetChains = gatherChains(targetNormalized, [&](const std::size_t t) {
      return m_SourceJoints[t] == NoSourceJoint;
   });
   for (const auto& [name, targetChain] : targetChains) {
      if (const auto sourceChain = sourceChains.find(name); sourceChain != sourceChains.end()) {
         PairChains(sourceChain->second, targetChain, m_SourceJoints);
      }
   }

   // The top of the mapped hierarchy: mapped joints with no mapped ancestor. Parents come first,
   // so a joint's ancestors have already been told whether they are mapped or below one.
   const std::span<const uint16_t> parents = target.GetParents();
   std::vector<bool> isBelowMapped(target.GetJointCount(), false);
   for (std::size_t t = 0; t < m_SourceJoints.size(); ++t) {
      const bool isMapped = m_SourceJoints[t] != NoSourceJoint;
      const bool hasMappedAncestor = parents[t] != NoParent && isBelowMapped[parents[t]];
      m_IsTranslated[t] = isMapped && !hasMappedAncestor;
      isBelowMapped[t] = isMapped || hasMappedAncestor;
      m_MappedJointCount += isMapped ? 1 : 0;
   }

   std::vector<rtm::vector4f> sourcePoints;
   std::vector<rtm::vector4f> targetPoints;
   const std::span<const rtm::vqvf> sourceRest = source.GetModelRestPose();
   const std::span<const rtm::vqvf> targetRest = target.GetModelRestPose();
   for (std::size_t t = 0; t < m_SourceJoints.size(); ++t) {
      if (m_SourceJoints[t] != NoSourceJoint) {
         sourcePoints.push_back(sourceRest[m_SourceJoints[t]].translation);
         targetPoints.push_back(targetRest[t].translation);
      }
   }
   rtm::quat_store(FindAxisRotation(sourcePoints, targetPoints), m_Orientation.data());

   // The hips: the first mapped joint (and so the highest in the hierarchy) whose distance from
   // the origin is at least a tenth of the furthest mapped joint's, in both skeletons. A "root"
   // joint at the feet is passed over, and the hips below it are found.
   float sourceFurthest = 0.0f;
   float targetFurthest = 0.0f;
   for (std::size_t i = 0; i < sourcePoints.size(); ++i) {
      const float sourceHeight = rtm::vector_length3(sourcePoints[i]);
      const float targetHeight = rtm::vector_length3(targetPoints[i]);
      sourceFurthest = std::max(sourceFurthest, sourceHeight);
      targetFurthest = std::max(targetFurthest, targetHeight);
   }
   for (std::size_t i = 0; i < sourcePoints.size(); ++i) {
      const float sourceHeight = rtm::vector_length3(sourcePoints[i]);
      const float targetHeight = rtm::vector_length3(targetPoints[i]);
      if (sourceHeight > 0.1f * sourceFurthest && targetHeight > 0.1f * targetFurthest) {
         m_Scale = targetHeight / sourceHeight;
         break;
      }
   }
}


uint32_t
Retarget::GetSourceJointCount() const {
   return m_SourceJointCount;
}


uint32_t
Retarget::GetTargetJointCount() const {
   return static_cast<uint32_t>(m_SourceJoints.size());
}


std::span<const uint16_t>
Retarget::GetSourceJoints() const {
   return m_SourceJoints;
}


uint32_t
Retarget::GetMappedJointCount() const {
   return m_MappedJointCount;
}


bool
Retarget::IsTranslated(const uint16_t targetJoint) const {
   return m_IsTranslated[targetJoint];
}


rtm::quatf
Retarget::GetOrientation() const {
   return rtm::quat_load(m_Orientation.data());
}


float
Retarget::GetScale() const {
   return m_Scale;
}


bool
Retarget::IsUsable() const {
   return m_MappedJointCount > 0;
}


void
RetargetPose(const Retarget& retarget, const Skeleton& source, const Skeleton& target, const std::span<const rtm::vqvf> sourcePose, const std::span<rtm::vqvf> targetPose, std::vector<rtm::vqvf>& scratch) {
   const uint32_t sourceCount = source.GetJointCount();
   const uint32_t targetCount = target.GetJointCount();
   PKZL_CORE_ASSERT(retarget.GetSourceJointCount() == sourceCount && retarget.GetTargetJointCount() == targetCount, "RetargetPose needs the skeletons the retarget was made for");
   PKZL_CORE_ASSERT(sourcePose.size() == sourceCount && targetPose.size() == targetCount, "RetargetPose needs a transform per joint");

   scratch.resize(std::size_t{sourceCount} + targetCount);
   const std::span<rtm::vqvf> sourceModel(scratch.data(), sourceCount);
   const std::span<rtm::vqvf> targetModel(scratch.data() + sourceCount, targetCount);
   LocalToModel(source, sourcePose, sourceModel);

   const std::span<const uint16_t> sourceJoints = retarget.GetSourceJoints();
   const std::span<const uint16_t> parents = target.GetParents();
   const std::span<const rtm::vqvf> sourceRestModel = source.GetModelRestPose();
   const std::span<const rtm::vqvf> targetRest = target.GetRestPose();
   const std::span<const rtm::vqvf> targetRestModel = target.GetModelRestPose();
   const rtm::quatf orientation = retarget.GetOrientation();
   const float scale = retarget.GetScale();

   for (uint32_t t = 0; t < targetCount; ++t) {
      const uint16_t parent = parents[t];
      const uint16_t s = sourceJoints[t];
      rtm::vqvf local = targetRest[t];
      if (s != NoSourceJoint) {
         // The change from rest in the source's model space, D = sourceRestModel⁻¹ sourceModel,
         // carried to the target's and applied after its rest, then taken back into the parent's
         // space (see "Rotation" in Retarget.h).
         const rtm::quatf change = rtm::quat_mul(rtm::quat_conjugate(sourceRestModel[s].rotation), sourceModel[s].rotation);
         const rtm::quatf model = rtm::quat_mul(targetRestModel[t].rotation, ChangeSpace(change, orientation));
         local.rotation = rtm::quat_normalize(parent == NoParent ? model : rtm::quat_mul(model, rtm::quat_conjugate(targetModel[parent].rotation)));

         if (retarget.IsTranslated(static_cast<uint16_t>(t))) {
            const rtm::vector4f offset = rtm::vector_sub(sourceModel[s].translation, sourceRestModel[s].translation);
            const rtm::vector4f position = rtm::vector_add(targetRestModel[t].translation, rtm::vector_mul(rtm::quat_mul_vector3(offset, orientation), scale));
            local.translation = parent == NoParent ? position : rtm::vqv_mul_point3(position, rtm::vqv_inverse(targetModel[parent], rtm::vector_set(1.0f)));
         }
      }
      targetPose[t] = local;
      targetModel[t] = parent == NoParent ? local : rtm::vqv_mul(local, targetModel[parent]);
   }
}


rtm::vqvf
RetargetRootMotion(const Retarget& retarget, const rtm::vqvf& motion) {
   const rtm::quatf orientation = retarget.GetOrientation();
   const rtm::vector4f translation = rtm::vector_mul(rtm::quat_mul_vector3(motion.translation, orientation), retarget.GetScale());
   return rtm::vqv_set(rtm::quat_normalize(ChangeSpace(motion.rotation, orientation)), translation, motion.scale);
}


Clip
RetargetClip(const Clip& clip, const Retarget& retarget, const Skeleton& source, const Skeleton& target) {
   if (clip.GetJointCount() != source.GetJointCount() || retarget.GetSourceJointCount() != source.GetJointCount() || retarget.GetTargetJointCount() != target.GetJointCount()) {
      throw std::invalid_argument(std::format("Retargeting a clip of {} joints from a skeleton of {} to one of {}, with a retarget made for {} and {}", clip.GetJointCount(), source.GetJointCount(), target.GetJointCount(), retarget.GetSourceJointCount(), retarget.GetTargetJointCount()));
   }

   // Every frame of the clip, retargeted, frame by frame in a block of targetCount transforms.
   const uint32_t frameCount = clip.GetFrameCount();
   const uint32_t targetCount = target.GetJointCount();
   std::vector<rtm::vqvf> sourcePose(source.GetJointCount());
   std::vector<rtm::vqvf> frames(std::size_t{frameCount} * targetCount);
   std::vector<rtm::vqvf> scratch;
   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      const float time = frameCount == 1 ? 0.0f : clip.GetDuration() * static_cast<float>(frame) / static_cast<float>(frameCount - 1);
      SampleClip(clip, source, time, sourcePose);
      if (clip.IsAdditive()) {
         ApplyAdditive(source.GetRestPose(), sourcePose, 1.0f, {}, sourcePose);
      }
      RetargetPose(retarget, source, target, sourcePose, std::span(frames).subspan(std::size_t{frame} * targetCount, targetCount), scratch);
   }

   // Tracks for what RetargetPose carries over: rotation for each mapped joint, translation for
   // those it translates. Everything else stays at the target's rest pose, as RetargetPose leaves
   // it, by having no track.
   constexpr float sameTolerance = 1e-6f;
   std::vector<ClipJoint> joints(targetCount);
   std::vector<rtm::quatf> rotations;
   std::vector<rtm::vector4f> translations;
   const std::span<const uint16_t> sourceJoints = retarget.GetSourceJoints();
   for (uint32_t t = 0; t < targetCount; ++t) {
      if (sourceJoints[t] == NoSourceJoint) {
         continue;
      }
      const auto at = [&](const uint32_t frame) -> const rtm::vqvf& {
         return frames[std::size_t{frame} * targetCount + t];
      };
      joints[t].rotation = AddTrack(rotations, frameCount, [&](const uint32_t frame) {
         return at(frame).rotation;
      },
                                    [](const rtm::quatf& a, const rtm::quatf& b) {
                                       return rtm::vector_all_near_equal(rtm::quat_to_vector(a), rtm::quat_to_vector(b), sameTolerance);
                                    });
      if (retarget.IsTranslated(static_cast<uint16_t>(t))) {
         joints[t].translation = AddTrack(translations, frameCount, [&](const uint32_t frame) {
            return at(frame).translation;
         },
                                          [](const rtm::vector4f& a, const rtm::vector4f& b) {
                                             return rtm::vector_all_near_equal3(a, b, sameTolerance);
                                          });
      }
   }

   std::vector<rtm::vqvf> rootMotion;
   rootMotion.reserve(clip.GetRootMotion().size());
   for (const rtm::vqvf& motion : clip.GetRootMotion()) {
      rootMotion.push_back(RetargetRootMotion(retarget, motion));
   }
   std::vector<ClipEvent> events(clip.GetEvents().begin(), clip.GetEvents().end());
   // A contact joint is renamed to the target joint it maps to, and its offset measured again on
   // the target's proportions, so a move lands the target's foot where its window aims. One that
   // maps to no joint of the target aims the root instead.
   std::vector<ClipWarpWindow> warpWindows(clip.GetWarpWindows().begin(), clip.GetWarpWindows().end());
   bool hasContacts = false;
   for (ClipWarpWindow& window : warpWindows) {
      if (window.contactJoint.empty()) {
         continue;
      }
      const std::optional<uint16_t> sourceJoint = source.FindJoint(window.contactJoint);
      const auto mapped = sourceJoint ? std::ranges::find(sourceJoints, *sourceJoint) : sourceJoints.end();
      window.contactJoint = mapped != sourceJoints.end() ? target.GetJointNames()[static_cast<std::size_t>(mapped - sourceJoints.begin())] : std::string();
      hasContacts = hasContacts || !window.contactJoint.empty();
   }
   Clip retargeted(clip.GetDuration(), frameCount, std::move(joints), std::move(rotations), std::move(translations), {}, std::move(rootMotion), std::move(events), false, std::move(warpWindows), std::vector<ClipCurve>(clip.GetCurves().begin(), clip.GetCurves().end()));
   if (hasContacts) {
      retargeted = MeasureWarpContacts(retargeted, target);
   }
   return clip.IsAdditive() ? MakeAdditiveClip(retargeted, target.GetRestPose()) : retargeted;
}


std::optional<uint16_t>
FindRetargetedJoint(const std::string_view name, const Skeleton& target, const ReferenceSkeleton& reference) {
   if (const std::optional<uint16_t> joint = target.FindJoint(name)) {
      return joint;
   }
   if (reference.skeleton == nullptr || reference.retarget == nullptr) {
      return std::nullopt;
   }
   PKZL_CORE_ASSERT(reference.retarget->GetSourceJointCount() == reference.skeleton->GetJointCount() && reference.retarget->GetTargetJointCount() == target.GetJointCount(), "FindRetargetedJoint needs the Retarget from the reference to the target");
   const std::optional<uint16_t> referenceJoint = reference.skeleton->FindJoint(name);
   if (!referenceJoint) {
      return std::nullopt;
   }
   // The map runs from target joints to source joints; a joint is found once, when a graph or mask
   // is first resolved for a skeleton, so a search of it is fine.
   const std::span<const uint16_t> sourceJoints = reference.retarget->GetSourceJoints();
   if (const auto found = std::ranges::find(sourceJoints, *referenceJoint); found != sourceJoints.end()) {
      return static_cast<uint16_t>(found - sourceJoints.begin());
   }
   return std::nullopt;
}


std::optional<RetargetedAttachment>
RetargetAttachment(const Retarget& retarget, const Skeleton& source, const Skeleton& target, const uint16_t sourceJoint, const rtm::vqvf& offset) {
   PKZL_CORE_ASSERT(retarget.GetSourceJointCount() == source.GetJointCount() && retarget.GetTargetJointCount() == target.GetJointCount(), "RetargetAttachment needs the Retarget from source to target");
   PKZL_CORE_ASSERT(sourceJoint < source.GetJointCount());

   // The target joint each source joint maps to: the map runs the other way.
   const std::span<const uint16_t> sourceJoints = retarget.GetSourceJoints();
   const auto findTargetJoint = [&](const uint16_t s) -> std::optional<uint16_t> {
      if (const auto found = std::ranges::find(sourceJoints, s); found != sourceJoints.end()) {
         return static_cast<uint16_t>(found - sourceJoints.begin());
      }
      return std::nullopt;
   };

   // The joint, or its nearest mapped ancestor, and the target joint it maps to.
   const std::span<const uint16_t> sourceParents = source.GetParents();
   uint16_t s = sourceJoint;
   std::optional<uint16_t> t = findTargetJoint(s);
   while (!t && sourceParents[s] != NoParent) {
      s = sourceParents[s];
      t = findTargetJoint(s);
   }
   if (!t) {
      return std::nullopt;
   }

   const rtm::vqvf& sourceJointRest = source.GetModelRestPose()[s];
   const rtm::vqvf& targetJointRest = target.GetModelRestPose()[*t];
   const rtm::quatf orientation = retarget.GetOrientation();

   // The attachment in the source's model space, in the rest pose. Attached to an unmapped joint,
   // it is placed by that joint's rest transform, and carried by the mapped ancestor's.
   const rtm::vqvf attachment = rtm::vqv_mul(offset, source.GetModelRestPose()[sourceJoint]);

   // The swing between the rest poses, of the bone that ends at the joint: from the nearest mapped
   // ancestor of the target joint to it, and from the source joint that ancestor maps to, to the
   // source joint, seen from the target's model space. None for a joint with no mapped ancestor
   // (the hips), as there is then no bone to compare.
   rtm::quatf swing = rtm::quat_identity();
   const std::span<const uint16_t> targetParents = target.GetParents();
   for (uint16_t ancestor = targetParents[*t]; ancestor != NoParent; ancestor = targetParents[ancestor]) {
      if (const uint16_t sourceAncestor = sourceJoints[ancestor]; sourceAncestor != NoSourceJoint) {
         const rtm::vector4f sourceBone = rtm::vector_sub(sourceJointRest.translation, source.GetModelRestPose()[sourceAncestor].translation);
         const rtm::vector4f targetBone = rtm::vector_sub(targetJointRest.translation, target.GetModelRestPose()[ancestor].translation);
         swing = RotationBetween(rtm::quat_mul_vector3(sourceBone, orientation), targetBone);
         break;
      }
   }

   // Carried to the target's model space about the joint: rotated by the orientation, then swung,
   // its distance from the joint scaled.
   const rtm::vector4f fromJoint = rtm::vector_sub(attachment.translation, sourceJointRest.translation);
   const rtm::vector4f carried = rtm::quat_mul_vector3(rtm::vector_mul(rtm::quat_mul_vector3(fromJoint, orientation), retarget.GetScale()), swing);
   const rtm::vector4f position = rtm::vector_add(targetJointRest.translation, carried);
   const rtm::quatf rotation = rtm::quat_mul(rtm::quat_mul(attachment.rotation, orientation), swing);

   // And back into the target joint's space.
   const rtm::vqvf inverseJoint = rtm::vqv_inverse(targetJointRest, rtm::vector_set(1.0f));
   RetargetedAttachment result{.joint = *t};
   result.offset = rtm::vqv_set(rtm::quat_normalize(rtm::quat_mul(rotation, rtm::quat_conjugate(targetJointRest.rotation))), rtm::vqv_mul_point3(position, inverseJoint), offset.scale);
   return result;
}

}
