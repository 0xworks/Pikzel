#include "PikzelAssetPipeline/RagdollFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JsonText.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

using Json = nlohmann::ordered_json;

constexpr std::string_view s_Format = "Pikzel Ragdoll";
//  2: what a ragdoll's muscles are made of is named so: "muscleHertz", "muscleDampingRatio" and
//     "muscleStrength", rather than "poweredHertz" and so on. Version 1 files are read by the old
//     names.
constexpr int64_t s_Version = 2;

// Indexed by RagdollShapeType and RagdollJointType.
constexpr std::array<std::string_view, 3> s_ShapeNames = {"capsule", "sphere", "box"};
constexpr std::array<std::string_view, 2> s_JointNames = {"ball", "hinge"};


// A float as the double with the shortest decimal form that reads back as the same float, so that
// 0.12f is written as 0.12 rather than as the double it widens to, 0.11999999731779099.
double
ToJsonNumber(const float value) {
   const std::string text = std::format("{}", value);
   double number = value;
   std::from_chars(text.data(), text.data() + text.size(), number);
   return number;
}


template<std::size_t N>
Json
ToJsonNumbers(const std::array<float, N>& values) {
   Json array = Json::array();
   for (const float value : values) {
      array.push_back(ToJsonNumber(value));
   }
   return array;
}


Json
WriteShape(const RagdollShape& shape) {
   Json json = {
      {"shape", s_ShapeNames[static_cast<std::size_t>(shape.type)]},
      {"center", ToJsonNumbers(shape.center)},
   };
   switch (shape.type) {
      case RagdollShapeType::Capsule:
         json["axis"] = ToJsonNumbers(shape.axis);
         json["radius"] = ToJsonNumber(shape.radius);
         json["halfLength"] = ToJsonNumber(shape.halfLength);
         break;
      case RagdollShapeType::Sphere:
         json["radius"] = ToJsonNumber(shape.radius);
         break;
      case RagdollShapeType::Box:
         json["halfExtents"] = ToJsonNumbers(shape.halfExtents);
         json["rotation"] = ToJsonNumbers(shape.rotation);
         break;
   }
   json["density"] = ToJsonNumber(shape.density);
   return json;
}


Json
WriteJoint(const RagdollJoint& joint) {
   Json json = {
      {"kind", s_JointNames[static_cast<std::size_t>(joint.type)]},
      {"axis", ToJsonNumbers(joint.axis)},
   };
   if (joint.type == RagdollJointType::Ball) {
      json["coneAngle"] = ToJsonNumber(joint.coneAngle);
      if (joint.coneAxis) {
         json["coneAxis"] = ToJsonNumbers(*joint.coneAxis);
      }
      json["lowerTwist"] = ToJsonNumber(joint.lowerTwistAngle);
      json["upperTwist"] = ToJsonNumber(joint.upperTwistAngle);
   } else {
      json["lowerAngle"] = ToJsonNumber(joint.lowerAngle);
      json["upperAngle"] = ToJsonNumber(joint.upperAngle);
   }
   return json;
}


// Reads the fields of one object of a ragdoll file, each checked for its type as it is read, so
// that an error names the bone and field it is in. A field that is missing keeps the value it
// already has. Ranges are left to CheckRagdollDefinition, which checks the whole ragdoll once it
// is read.
class FieldReader {
public:
   FieldReader(const Json& json, std::string where)
   : m_Json(json)
   , m_Where(std::move(where)) {
      if (!m_Json.is_object()) {
         throw std::runtime_error(std::format("{} must be an object", m_Where));
      }
   }

   const Json* Find(const std::string_view key) const {
      const auto found = m_Json.find(key);
      return found != m_Json.end() ? &*found : nullptr;
   }

   void ReadFloat(const std::string_view key, float& value) const {
      if (const Json* found = Find(key)) {
         if (!found->is_number()) {
            throw std::runtime_error(std::format("'{}' of {} must be a number", key, m_Where));
         }
         value = found->get<float>();
      }
   }

   void ReadBool(const std::string_view key, bool& value) const {
      if (const Json* found = Find(key)) {
         if (!found->is_boolean()) {
            throw std::runtime_error(std::format("'{}' of {} must be true or false", key, m_Where));
         }
         value = found->get<bool>();
      }
   }

   template<std::size_t N>
   void ReadFloats(const std::string_view key, std::array<float, N>& values) const {
      if (const Json* found = Find(key)) {
         if (!found->is_array() || found->size() != N || !std::ranges::all_of(*found, &Json::is_number)) {
            throw std::runtime_error(std::format("'{}' of {} must be an array of {} numbers", key, m_Where, N));
         }
         for (std::size_t i = 0; i < N; ++i) {
            values[i] = (*found)[i].template get<float>();
         }
      }
   }

   // A direction or rotation, normalised if it is not already of unit length (one that is, is kept
   // exactly, so that files round-trip). A zero vector is left for CheckRagdollDefinition to
   // reject.
   template<std::size_t N>
   void ReadUnit(const std::string_view key, std::array<float, N>& values) const {
      ReadFloats(key, values);
      float lengthSquared = 0.0f;
      for (const float value : values) {
         lengthSquared += value * value;
      }
      if (lengthSquared > 0.0f && std::isfinite(lengthSquared) && std::abs(lengthSquared - 1.0f) > 1e-6f) {
         const float length = std::sqrt(lengthSquared);
         for (float& value : values) {
            value /= length;
         }
      }
   }

   std::string ReadString(const std::string_view key) const {
      const Json* found = Find(key);
      if (found == nullptr) {
         return {};
      }
      if (!found->is_string()) {
         throw std::runtime_error(std::format("'{}' of {} must be a string", key, m_Where));
      }
      return found->get<std::string>();
   }

   // One of names, as its index, or fallback if the field is missing.
   template<std::size_t N>
   std::size_t ReadName(const std::string_view key, const std::array<std::string_view, N>& names, const std::size_t fallback) const {
      if (Find(key) == nullptr) {
         return fallback;
      }
      const std::string name = ReadString(key);
      const auto known = std::ranges::find(names, name);
      if (known == names.end()) {
         throw std::runtime_error(std::format("'{}' of {} is '{}', which is not one this engine knows", key, m_Where, name));
      }
      return static_cast<std::size_t>(known - names.begin());
   }

private:
   const Json& m_Json;
   // Owned, as callers make it on the spot.
   std::string m_Where;
};


RagdollBone
ReadBone(const Json& json, const std::size_t index, const int64_t version) {
   RagdollBone bone;
   const std::string where = std::format("bone {}", index);
   const FieldReader reader(json, where);
   bone.joint = reader.ReadString("name");
   if (bone.joint.empty()) {
      throw std::runtime_error(std::format("{} has no 'name': the joint it moves", where));
   }
   const std::string boneWhere = std::format("bone '{}'", bone.joint);
   const FieldReader fields(json, boneWhere);
   bone.parent = fields.ReadString("parent");

   RagdollShape& shape = bone.shape;
   shape.type = static_cast<RagdollShapeType>(fields.ReadName("shape", s_ShapeNames, static_cast<std::size_t>(shape.type)));
   fields.ReadFloats("center", shape.center);
   fields.ReadUnit("axis", shape.axis);
   fields.ReadFloat("radius", shape.radius);
   fields.ReadFloat("halfLength", shape.halfLength);
   fields.ReadFloats("halfExtents", shape.halfExtents);
   fields.ReadUnit("rotation", shape.rotation);
   fields.ReadFloat("density", shape.density);
   fields.ReadBool("selfColliding", bone.isSelfColliding);

   const Json* constraint = fields.Find("constraint");
   if (bone.parent.empty() && constraint != nullptr) {
      throw std::runtime_error(std::format("{} has a constraint, but no parent to hold it to", boneWhere));
   }
   if (!bone.parent.empty() && constraint == nullptr) {
      throw std::runtime_error(std::format("{} has a parent, but no constraint holding it there", boneWhere));
   }
   const std::string_view strengthKey = version < 2 ? "poweredStrength" : "muscleStrength";
   if (constraint != nullptr) {
      const FieldReader joint(*constraint, std::format("the constraint of bone '{}'", bone.joint));
      RagdollJoint& limits = bone.constraint;
      limits.type = static_cast<RagdollJointType>(joint.ReadName("kind", s_JointNames, static_cast<std::size_t>(limits.type)));
      joint.ReadUnit("axis", limits.axis);
      joint.ReadFloat("coneAngle", limits.coneAngle);
      if (joint.Find("coneAxis") != nullptr) {
         std::array<float, 3> coneAxis = {};
         joint.ReadUnit("coneAxis", coneAxis);
         limits.coneAxis = coneAxis;
      }
      joint.ReadFloat("lowerTwist", limits.lowerTwistAngle);
      joint.ReadFloat("upperTwist", limits.upperTwistAngle);
      joint.ReadFloat("lowerAngle", limits.lowerAngle);
      joint.ReadFloat("upperAngle", limits.upperAngle);
      fields.ReadUnit("relaxedRotation", bone.relaxedRotation);
      fields.ReadFloat(strengthKey, bone.muscleStrength);
   } else if (fields.Find("relaxedRotation") != nullptr) {
      throw std::runtime_error(std::format("{} has a relaxed rotation, but no parent to relax towards", boneWhere));
   } else if (fields.Find(strengthKey) != nullptr) {
      throw std::runtime_error(std::format("{} has a muscle strength, but no joint for the muscles to move", boneWhere));
   }
   return bone;
}

}


std::string
WriteRagdollSource(const RagdollSource& source) {
   Json bones = Json::array();
   for (const RagdollBone& bone : source.ragdoll.bones) {
      Json json = {{"name", bone.joint}};
      if (!bone.parent.empty()) {
         json["parent"] = bone.parent;
      }
      json.update(WriteShape(bone.shape));
      if (bone.isSelfColliding) {
         json["selfColliding"] = true;
      }
      if (!bone.parent.empty()) {
         json["constraint"] = WriteJoint(bone.constraint);
         // Written only when the bone relaxes somewhere other than its bind pose.
         if (bone.relaxedRotation != RagdollBone{}.relaxedRotation) {
            json["relaxedRotation"] = ToJsonNumbers(bone.relaxedRotation);
         }
         if (bone.muscleStrength != RagdollBone{}.muscleStrength) {
            json["muscleStrength"] = ToJsonNumber(bone.muscleStrength);
         }
      }
      bones.push_back(std::move(json));
   }
   const Json json = {
      {"format", s_Format},
      {"version", s_Version},
      {"skeleton", source.skeleton.IsNull() ? std::string() : std::format("{}", source.skeleton)},
      {"jointFriction", ToJsonNumber(source.ragdoll.jointFriction)},
      {"relaxedHertz", ToJsonNumber(source.ragdoll.relaxedHertz)},
      {"relaxedDampingRatio", ToJsonNumber(source.ragdoll.relaxedDampingRatio)},
      {"limitFriction", ToJsonNumber(source.ragdoll.limitFriction)},
      {"softLimitAngle", ToJsonNumber(source.ragdoll.softLimitAngle)},
      {"muscleHertz", ToJsonNumber(source.ragdoll.muscleHertz)},
      {"muscleDampingRatio", ToJsonNumber(source.ragdoll.muscleDampingRatio)},
      {"bones", std::move(bones)},
   };
   return WriteJsonText(json);
}


RagdollSource
ParseRagdollSource(const std::string_view text) {
   Json json;
   try {
      json = Json::parse(text);
   } catch (const Json::exception& e) {
      throw std::runtime_error(e.what());
   }
   // As for bone masks, fields of the wrong type count as missing here, so that any file that is
   // not a ragdoll is reported as one, rather than by the JSON library.
   const auto getString = [&](const std::string_view key) {
      const auto found = json.find(key);
      return found != json.end() && found->is_string() ? found->get<std::string>() : std::string();
   };
   if (!json.is_object() || getString("format") != s_Format) {
      throw std::runtime_error("it is not a ragdoll file");
   }
   const auto versionField = json.find("version");
   const int64_t version = versionField != json.end() && versionField->is_number_integer() ? versionField->get<int64_t>() : 0;
   if (version < 1 || version > s_Version) {
      throw std::runtime_error(std::format("version {} is not supported (this engine reads up to version {})", version, s_Version));
   }

   RagdollSource source;
   if (const std::string skeleton = getString("skeleton"); !skeleton.empty()) {
      const std::optional<Guid> id = ParseGuid(skeleton);
      if (!id) {
         throw std::runtime_error(std::format("'{}' is not a skeleton's id", skeleton));
      }
      source.skeleton = *id;
   }
   const FieldReader root(json, "the ragdoll");
   root.ReadFloat("jointFriction", source.ragdoll.jointFriction);
   root.ReadFloat("relaxedHertz", source.ragdoll.relaxedHertz);
   root.ReadFloat("relaxedDampingRatio", source.ragdoll.relaxedDampingRatio);
   root.ReadFloat("limitFriction", source.ragdoll.limitFriction);
   root.ReadFloat("softLimitAngle", source.ragdoll.softLimitAngle);
   root.ReadFloat(version < 2 ? "poweredHertz" : "muscleHertz", source.ragdoll.muscleHertz);
   root.ReadFloat(version < 2 ? "poweredDampingRatio" : "muscleDampingRatio", source.ragdoll.muscleDampingRatio);
   if (const Json* bones = root.Find("bones")) {
      if (!bones->is_array()) {
         throw std::runtime_error("'bones' must be an array of bones");
      }
      for (std::size_t i = 0; i < bones->size(); ++i) {
         source.ragdoll.bones.push_back(ReadBone((*bones)[i], i, version));
      }
   }
   try {
      CheckRagdollDefinition(source.ragdoll);
   } catch (const std::invalid_argument& e) {
      throw std::runtime_error(e.what());
   }
   return source;
}


RagdollSource
LoadRagdollSource(const std::filesystem::path& path) {
   try {
      const std::vector<std::byte> bytes = Filesystem::ReadBinaryFile(path);
      return ParseRagdollSource(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the ragdoll '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


void
SaveRagdollSource(const std::filesystem::path& path, const RagdollSource& source) {
   try {
      const std::string text = WriteRagdollSource(source);
      Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to write the ragdoll '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}

}
