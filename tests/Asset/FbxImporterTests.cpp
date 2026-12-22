#include "PikzelAssetPipeline/FbxImporter.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-4f;

// A small ASCII FBX file, written as 3ds Max writes them: Z up and centimetres, so that the
// importer's conversion to Y up and metres shows. It holds:
//  - "Quad", a node translated 50 cm up (+Z), with a one-polygon quad mesh: corners at
//    (0, 0), (100, 0), (100, 100) and (0, 100) cm in the XY plane, normals +Z, and texture
//    coordinates (0, 0) to (1, 1) at the matching corners. Its material "Red" is a red Phong
//    material whose diffuse color is connected to checker.tga, given by an absolute path
//    from another machine, so that the importer must find it next to the file;
//  - "Root" and its child "Tip", 100 cm along +Y, which skin the quad: corners 0 and 1 follow
//    Root, corner 3 follows Tip, and corner 2 is 25% Root and 75% Tip. Each cluster's
//    TransformLink is its bone's world transform at binding, and its Transform the mesh's,
//    relative to the bone (the inverse of TransformLink, then the mesh's world transform), as
//    the FBX SDK writes it;
//  - "Wave", an animation that moves Tip linearly from 0 to 100 cm along X over a second.
constexpr std::string_view s_Fbx = R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
	FBXHeaderVersion: 1003
	FBXVersion: 7400
	Creator: "Pikzel tests"
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",2
		P: "UpAxisSign", "int", "Integer", "",1
		P: "FrontAxis", "int", "Integer", "",1
		P: "FrontAxisSign", "int", "Integer", "",-1
		P: "CoordAxis", "int", "Integer", "",0
		P: "CoordAxisSign", "int", "Integer", "",1
		P: "UnitScaleFactor", "double", "Number", "",1
	}
}
Objects:  {
	Geometry: 1001, "Geometry::Quad", "Mesh" {
		Vertices: *12 {
			a: 0,0,0,100,0,0,100,100,0,0,100,0
		}
		PolygonVertexIndex: *4 {
			a: 0,1,2,-4
		}
		GeometryVersion: 124
		LayerElementNormal: 0 {
			Version: 102
			Name: ""
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "Direct"
			Normals: *12 {
				a: 0,0,1,0,0,1,0,0,1,0,0,1
			}
		}
		LayerElementUV: 0 {
			Version: 101
			Name: "map1"
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "IndexToDirect"
			UV: *8 {
				a: 0,0,1,0,1,1,0,1
			}
			UVIndex: *4 {
				a: 0,1,2,3
			}
		}
		LayerElementMaterial: 0 {
			Version: 101
			Name: ""
			MappingInformationType: "AllSame"
			ReferenceInformationType: "IndexToDirect"
			Materials: *1 {
				a: 0
			}
		}
		Layer: 0 {
			Version: 100
			LayerElement:  {
				Type: "LayerElementNormal"
				TypedIndex: 0
			}
			LayerElement:  {
				Type: "LayerElementUV"
				TypedIndex: 0
			}
			LayerElement:  {
				Type: "LayerElementMaterial"
				TypedIndex: 0
			}
		}
	}
	Model: 1000, "Model::Quad", "Mesh" {
		Version: 232
		Properties70:  {
			P: "Lcl Translation", "Lcl Translation", "", "A",0,0,50
		}
	}
	Model: 1004, "Model::Root", "LimbNode" {
		Version: 232
	}
	Model: 1005, "Model::Tip", "LimbNode" {
		Version: 232
		Properties70:  {
			P: "Lcl Translation", "Lcl Translation", "", "A",0,100,0
		}
	}
	Material: 1002, "Material::Red", "" {
		Version: 102
		ShadingModel: "phong"
		MultiLayer: 0
		Properties70:  {
			P: "DiffuseColor", "Color", "", "A",1,0,0
		}
	}
	Texture: 1003, "Texture::Checker", "" {
		Type: "TextureVideoClip"
		Version: 202
		TextureName: "Texture::Checker"
		FileName: "C:\Nowhere\Textures\checker.tga"
		RelativeFilename: "..\..\Nowhere\Textures\checker.tga"
	}
	Deformer: 1006, "Deformer::Skin", "Skin" {
		Version: 101
		Link_DeformAcuracy: 50
	}
	Deformer: 1007, "SubDeformer::Root", "Cluster" {
		Version: 100
		Indexes: *3 {
			a: 0,1,2
		}
		Weights: *3 {
			a: 1,1,0.25
		}
		Transform: *16 {
			a: 1,0,0,0,0,1,0,0,0,0,1,0,0,0,50,1
		}
		TransformLink: *16 {
			a: 1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1
		}
	}
	Deformer: 1008, "SubDeformer::Tip", "Cluster" {
		Version: 100
		Indexes: *2 {
			a: 2,3
		}
		Weights: *2 {
			a: 0.75,1
		}
		Transform: *16 {
			a: 1,0,0,0,0,1,0,0,0,0,1,0,0,-100,50,1
		}
		TransformLink: *16 {
			a: 1,0,0,0,0,1,0,0,0,0,1,0,0,100,0,1
		}
	}
	AnimationStack: 1009, "AnimStack::Wave", "" {
		Properties70:  {
			P: "LocalStop", "KTime", "Time", "",46186158000
			P: "ReferenceStop", "KTime", "Time", "",46186158000
		}
	}
	AnimationLayer: 1010, "AnimLayer::BaseLayer", "" {
	}
	AnimationCurveNode: 1011, "AnimCurveNode::T", "" {
		Properties70:  {
			P: "d|X", "Number", "", "A",0
			P: "d|Y", "Number", "", "A",100
			P: "d|Z", "Number", "", "A",0
		}
	}
	AnimationCurve: 1012, "AnimCurve::", "" {
		Default: 0
		KeyVer: 4009
		KeyTime: *2 {
			a: 0,46186158000
		}
		KeyValueFloat: *2 {
			a: 0,100
		}
		KeyAttrFlags: *1 {
			a: 4
		}
		KeyAttrDataFloat: *4 {
			a: 0,0,0,0
		}
		KeyAttrRefCount: *1 {
			a: 2
		}
	}
}
Connections:  {
	C: "OO",1000,0
	C: "OO",1004,0
	C: "OO",1005,1004
	C: "OO",1001,1000
	C: "OO",1002,1000
	C: "OP",1003,1002, "DiffuseColor"
	C: "OO",1006,1001
	C: "OO",1007,1006
	C: "OO",1008,1006
	C: "OO",1004,1007
	C: "OO",1005,1008
	C: "OO",1010,1009
	C: "OO",1011,1010
	C: "OP",1011,1005, "Lcl Translation"
	C: "OP",1012,1011, "d|X"
}
)";


// An uncompressed 24-bit TGA of 2 x 2 red texels. TGA stores blue, green, red.
std::vector<std::byte>
BuildRedTga() {
   std::vector<std::byte> tga(18, std::byte{0});
   tga[2] = std::byte{2};  // uncompressed true color
   tga[12] = std::byte{2}; // width
   tga[14] = std::byte{2}; // height
   tga[16] = std::byte{24};
   for (int i = 0; i < 4; ++i) {
      tga.insert(tga.end(), {std::byte{0}, std::byte{0}, std::byte{255}});
   }
   return tga;
}


void
WriteFile(const std::filesystem::path& path, const std::string_view contents) {
   std::ofstream file(path, std::ios::binary);
   file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
}


void
WriteFile(const std::filesystem::path& path, const std::vector<std::byte>& contents) {
   std::ofstream file(path, std::ios::binary);
   file.write(reinterpret_cast<const char*>(contents.data()), static_cast<std::streamsize>(contents.size()));
}


std::optional<uint32_t>
FindNode(const pk::ModelData& model, const std::string_view name) {
   const auto it = std::ranges::find(model.nodes, name, &pk::NodeData::name);
   return it != model.nodes.end() ? std::optional(static_cast<uint32_t>(it - model.nodes.begin())) : std::nullopt;
}


void
CheckVector(const rtm::vector4f actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, s_Tolerance));
}


void
CheckMatrix(const rtm::matrix3x4f& actual, const rtm::matrix3x4f& expected) {
   for (const auto axis : {rtm::axis4::x, rtm::axis4::y, rtm::axis4::z, rtm::axis4::w}) {
      const rtm::vector4f a = rtm::matrix_get_axis(actual, axis);
      const rtm::vector4f e = rtm::matrix_get_axis(expected, axis);
      CheckVector(a, rtm::vector_get_x(e), rtm::vector_get_y(e), rtm::vector_get_z(e));
   }
}

}


TEST_CASE("An FBX file is converted to Y up and metres", "[asset][fbx]") {
   const TemporaryDirectory directory("FbxSpace");
   WriteFile(directory.GetPath() / "Test.fbx", s_Fbx);
   WriteFile(directory.GetPath() / "checker.tga", BuildRedTga());
   const pk::ModelData model = pk::ImportFbx(directory.GetPath() / "Test.fbx");

   REQUIRE(model.nodes.size() == 3);
   CHECK(model.rootNodes.size() == 2);
   const std::optional<uint32_t> quad = FindNode(model, "Quad");
   const std::optional<uint32_t> root = FindNode(model, "Root");
   const std::optional<uint32_t> tip = FindNode(model, "Tip");
   REQUIRE(quad);
   REQUIRE(root);
   REQUIRE(tip);
   CHECK(model.nodes[*tip].parent == root);

   // One polygon of four corners: two triangles sharing two of four vertices.
   REQUIRE(model.nodes[*quad].mesh);
   const pk::MeshData& mesh = model.meshes[*model.nodes[*quad].mesh];
   REQUIRE(mesh.submeshes.size() == 1);
   const pk::SubmeshData& submesh = mesh.submeshes[0];
   CHECK(submesh.indexCount == 6);
   CHECK(submesh.vertexCount == 4);

   // In the world, the quad lies flat (its +Z normal now +Y) half a metre up, and spans a
   // metre along X and along -Z (FBX's +Y).
   const std::vector<rtm::matrix3x4f> world = pk::ComputeWorldTransforms(model);
   const rtm::matrix3x4f& quadWorld = world[*quad];
   bool isOriginFound = false;
   bool isFarCornerFound = false;
   for (uint32_t i = submesh.baseVertex; i < submesh.baseVertex + submesh.vertexCount; ++i) {
      const pk::MeshVertex& vertex = model.vertices[i];
      const rtm::vector4f position = rtm::matrix_mul_point3(rtm::vector_load3(vertex.position.data()), quadWorld);
      const rtm::vector4f normal = rtm::vector_normalize3(rtm::matrix_mul_vector3(rtm::vector_load3(vertex.normal.data()), quadWorld));
      CHECK_THAT(rtm::vector_get_y(position), WithinAbs(0.5f, s_Tolerance));
      CheckVector(normal, 0.0f, 1.0f, 0.0f);

      // Texture coordinates are flipped vertically: FBX's (0, 0) is the bottom-left corner.
      if (rtm::vector_all_near_equal3(position, rtm::vector_set(0.0f, 0.5f, 0.0f), s_Tolerance)) {
         isOriginFound = true;
         CHECK_THAT(vertex.uv[0], WithinAbs(0.0f, s_Tolerance));
         CHECK_THAT(vertex.uv[1], WithinAbs(1.0f, s_Tolerance));
      }
      if (rtm::vector_all_near_equal3(position, rtm::vector_set(1.0f, 0.5f, -1.0f), s_Tolerance)) {
         isFarCornerFound = true;
         CHECK_THAT(vertex.uv[0], WithinAbs(1.0f, s_Tolerance));
         CHECK_THAT(vertex.uv[1], WithinAbs(0.0f, s_Tolerance));
      }
   }
   CHECK(isOriginFound);
   CHECK(isFarCornerFound);
}


TEST_CASE("FBX materials and textures are imported", "[asset][fbx]") {
   const TemporaryDirectory directory("FbxMaterial");
   WriteFile(directory.GetPath() / "checker.tga", BuildRedTga());

   SECTION("A texture given by a path from another machine is found next to the file") {
      WriteFile(directory.GetPath() / "Test.fbx", s_Fbx);
      const pk::ModelData model = pk::ImportFbx(directory.GetPath() / "Test.fbx");

      REQUIRE(model.materials.size() == 1);
      const pk::MaterialData& material = model.materials[0];
      CHECK(material.name == "Red");
      CHECK(model.meshes[0].submeshes[0].material == 0u);
      REQUIRE(material.baseColorImage);

      // The texture replaces the diffuse color it is connected to.
      CHECK(material.baseColor == std::array{1.0f, 1.0f, 1.0f});
      CHECK(material.geometryOpacity == 1.0f);
      CHECK(material.alphaMode == pk::AlphaMode::Opaque);

      const pk::ImageData& image = model.images[*material.baseColorImage].image;
      CHECK(image.width == 2);
      CHECK(image.height == 2);
      CHECK(image.colorSpace == pk::ColorSpace::Srgb);
      CHECK(image.mipCount == 2);
      CHECK(image.texels[0] == std::byte{255});
      CHECK(image.texels[1] == std::byte{0});
      CHECK(image.texels[2] == std::byte{0});
      CHECK(image.texels[3] == std::byte{255});

      const std::vector<std::filesystem::path> dependencies = pk::ListFbxDependencies(directory.GetPath() / "Test.fbx");
      REQUIRE(dependencies.size() == 1);
      CHECK(std::filesystem::equivalent(dependencies[0], directory.GetPath() / "checker.tga"));
   }

   SECTION("A Phong material's gloss map is inverted, and its specular color map kept") {
      // The checker (pure red) is also connected to the specular exponent, as a gloss map,
      // and to the specular color, as Mixamo characters' materials are.
      std::string fbx(s_Fbx);
      const std::string_view diffuseConnection = R"(C: "OP",1003,1002, "DiffuseColor")";
      const std::size_t at = fbx.find(diffuseConnection);
      REQUIRE(at != std::string::npos);
      fbx.insert(at + diffuseConnection.size(), "\n\tC: \"OP\",1003,1002, \"ShininessExponent\"\n\tC: \"OP\",1003,1002, \"SpecularColor\"");
      WriteFile(directory.GetPath() / "Test.fbx", fbx);
      const pk::ModelData model = pk::ImportFbx(directory.GetPath() / "Test.fbx");

      REQUIRE(model.materials.size() == 1);
      const pk::MaterialData& material = model.materials[0];
      CHECK(material.specularColorImage == material.baseColorImage);
      CHECK_FALSE(material.specularWeightImage);

      // Gloss is read from the red channel, which is full, so the surface is fully glossy:
      // roughness (green) 0. Read as roughness without inverting, it would be 255.
      REQUIRE(material.metalnessRoughnessImage);
      CHECK(material.specularRoughness == 1.0f);
      const pk::ImageData& packed = model.images[*material.metalnessRoughnessImage].image;
      CHECK(packed.colorSpace == pk::ColorSpace::Linear);
      CHECK(packed.texels[1] == std::byte{0});
   }

   SECTION("An image file whose texture the caller has is shared, not decoded") {
      WriteFile(directory.GetPath() / "Test.fbx", s_Fbx);
      const pk::AssetId checkerId{.High = 7, .Low = 7};
      std::vector<std::pair<std::filesystem::path, pk::ColorSpace>> asked;
      const pk::ModelData model = pk::ImportFbx(directory.GetPath() / "Test.fbx", [&](const std::filesystem::path& file, const pk::ColorSpace colorSpace) {
         asked.emplace_back(file, colorSpace);
         return std::optional(checkerId);
      });

      REQUIRE(asked.size() == 1);
      CHECK(std::filesystem::equivalent(asked[0].first, directory.GetPath() / "checker.tga"));
      CHECK(asked[0].second == pk::ColorSpace::Srgb);
      REQUIRE(model.materials[0].baseColorImage);
      const pk::ModelImage& image = model.images[*model.materials[0].baseColorImage];
      CHECK(image.sharedTexture == checkerId);
      CHECK(image.image.colorSpace == pk::ColorSpace::Srgb);
      CHECK(image.image.texels.empty());
   }

   SECTION("A texture that cannot be found is left out, and the color used instead") {
      std::string fbx(s_Fbx);
      for (std::size_t at = fbx.find("checker.tga"); at != std::string::npos; at = fbx.find("checker.tga")) {
         fbx.replace(at, std::string_view("checker.tga").size(), "missing.tga");
      }
      WriteFile(directory.GetPath() / "Test.fbx", fbx);
      const pk::ModelData model = pk::ImportFbx(directory.GetPath() / "Test.fbx");

      REQUIRE(model.materials.size() == 1);
      CHECK_FALSE(model.materials[0].baseColorImage);
      CHECK(model.images.empty());
      CHECK_THAT(model.materials[0].baseColor[0], WithinAbs(1.0f, s_Tolerance));
      CHECK_THAT(model.materials[0].baseColor[1], WithinAbs(0.0f, s_Tolerance));
      CHECK_THAT(model.materials[0].baseColor[2], WithinAbs(0.0f, s_Tolerance));
      CHECK(pk::ListFbxDependencies(directory.GetPath() / "Test.fbx").empty());
   }
}


TEST_CASE("FBX skins are imported", "[asset][fbx][animation]") {
   const TemporaryDirectory directory("FbxSkin");
   WriteFile(directory.GetPath() / "Test.fbx", s_Fbx);
   WriteFile(directory.GetPath() / "checker.tga", BuildRedTga());
   const pk::ModelData model = pk::ImportFbx(directory.GetPath() / "Test.fbx");

   const std::optional<uint32_t> quad = FindNode(model, "Quad");
   const std::optional<uint32_t> root = FindNode(model, "Root");
   const std::optional<uint32_t> tip = FindNode(model, "Tip");
   REQUIRE(quad);
   REQUIRE(root);
   REQUIRE(tip);

   REQUIRE(model.skins.size() == 1);
   const pk::SkinData& skin = model.skins[0];
   CHECK(skin.joints == std::vector{*root, *tip});
   CHECK(model.nodes[*quad].skin == 0u);
   const pk::MeshData& mesh = model.meshes[*model.nodes[*quad].mesh];
   CHECK(mesh.isSkinned);
   REQUIRE(model.skinVertices.size() == model.vertices.size());

   // In the bind pose, a vertex taken into a joint's space by its inverse bind matrix and
   // back out by the joint's world transform lands where the mesh's node puts it.
   const std::vector<rtm::matrix3x4f> world = pk::ComputeWorldTransforms(model);
   for (std::size_t j = 0; j < skin.joints.size(); ++j) {
      CheckMatrix(rtm::matrix_mul(skin.inverseBindMatrices[j], world[skin.joints[j]]), world[*quad]);
   }

   // Each corner's weights, by its place in the world (see s_Fbx). Joint indices are into the
   // skin: 0 is Root, 1 is Tip.
   const pk::SubmeshData& submesh = mesh.submeshes[0];
   for (uint32_t i = submesh.baseVertex; i < submesh.baseVertex + submesh.vertexCount; ++i) {
      const rtm::vector4f position = rtm::matrix_mul_point3(rtm::vector_load3(model.vertices[i].position.data()), world[*quad]);
      const pk::SkinVertex& vertex = model.skinVertices[i];
      float sum = 0.0f;
      for (const float weight : vertex.weights) {
         sum += weight;
      }
      CHECK_THAT(sum, WithinAbs(1.0f, s_Tolerance));
      if (rtm::vector_all_near_equal3(position, rtm::vector_set(1.0f, 0.5f, -1.0f), s_Tolerance)) {
         // Corner 2: the larger weight comes first.
         CHECK(vertex.joints[0] == 1);
         CHECK_THAT(vertex.weights[0], WithinAbs(0.75f, s_Tolerance));
         CHECK(vertex.joints[1] == 0);
         CHECK_THAT(vertex.weights[1], WithinAbs(0.25f, s_Tolerance));
      } else if (rtm::vector_all_near_equal3(position, rtm::vector_set(0.0f, 0.5f, -1.0f), s_Tolerance)) {
         CHECK(vertex.joints[0] == 1);
         CHECK_THAT(vertex.weights[0], WithinAbs(1.0f, s_Tolerance));
      } else {
         CHECK(vertex.joints[0] == 0);
         CHECK_THAT(vertex.weights[0], WithinAbs(1.0f, s_Tolerance));
      }
   }
}


TEST_CASE("FBX animation stacks are baked into channels", "[asset][fbx][animation]") {
   const TemporaryDirectory directory("FbxAnimation");
   WriteFile(directory.GetPath() / "Test.fbx", s_Fbx);
   WriteFile(directory.GetPath() / "checker.tga", BuildRedTga());
   const pk::ModelData model = pk::ImportFbx(directory.GetPath() / "Test.fbx");

   REQUIRE(model.animations.size() == 1);
   const pk::AnimationData& animation = model.animations[0];
   CHECK(animation.name == "Wave");

   const std::optional<uint32_t> tip = FindNode(model, "Tip");
   REQUIRE(tip);
   const auto channel = std::ranges::find_if(animation.channels, [&](const pk::AnimationChannelData& c) {
      return c.node == *tip && c.path == pk::AnimationPath::Translation;
   });
   REQUIRE(channel != animation.channels.end());
   CHECK(channel->interpolation == pk::AnimationInterpolation::Linear);
   REQUIRE(channel->times.size() >= 2);
   CHECK_THAT(channel->times.front(), WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(channel->times.back(), WithinAbs(1.0f, s_Tolerance));

   // Tip moves a metre (100 cm) in a second, at a steady speed.
   const rtm::vector4f start = pk::SampleAnimationChannel(*channel, 0.0f);
   const rtm::vector4f middle = pk::SampleAnimationChannel(*channel, 0.5f);
   const rtm::vector4f end = pk::SampleAnimationChannel(*channel, 1.0f);
   CHECK_THAT(rtm::vector_distance3(start, end), WithinAbs(1.0f, s_Tolerance));
   const rtm::vector4f halfway = rtm::vector_lerp(start, end, 0.5f);
   CheckVector(middle, rtm::vector_get_x(halfway), rtm::vector_get_y(halfway), rtm::vector_get_z(halfway));
}


TEST_CASE("FBX files that cannot be imported throw", "[asset][fbx]") {
   const TemporaryDirectory directory("FbxErrors");

   SECTION("A missing file") {
      CHECK_THROWS_AS(pk::ImportFbx(directory.GetPath() / "Missing.fbx"), std::runtime_error);
      CHECK_THROWS_AS(pk::ListFbxDependencies(directory.GetPath() / "Missing.fbx"), std::runtime_error);
   }

   SECTION("A file that is not FBX") {
      WriteFile(directory.GetPath() / "Garbage.fbx", std::string_view("This is not an FBX file."));
      CHECK_THROWS_AS(pk::ImportFbx(directory.GetPath() / "Garbage.fbx"), std::runtime_error);
   }
}
