#include "Pikzel/Asset/ModelSplitter.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <vector>

namespace pk = Pikzel;

namespace {

const pk::AssetId s_SourceId{.High = 0x1234, .Low = 0x5678};


rtm::vqvf Translation(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


// Two meshes sharing the model's arrays (one with two submeshes), two materials with the
// same name, an unnamed image used by one of them, and a root node with a light whose child
// has mesh 1.
pk::ModelData MakeModel() {
   pk::ModelData model;
   for (int i = 0; i < 9; ++i) {
      model.vertices.push_back({.position = {float(i), 0.0f, 0.0f}});
   }
   model.indices = {0, 1, 2, 0, 1, 2, 0, 1, 2};
   model.meshes.push_back({.name = "Body", .submeshes = {{.firstIndex = 0, .indexCount = 3, .baseVertex = 0, .vertexCount = 3, .material = 0}}});
   model.meshes.push_back({.name = "", .submeshes = {{.firstIndex = 3, .indexCount = 3, .baseVertex = 3, .vertexCount = 3, .material = 1}, {.firstIndex = 6, .indexCount = 3, .baseVertex = 6, .vertexCount = 3}}});
   model.materials.push_back({.name = "Paint", .baseColorImage = 0});
   model.materials.push_back({.name = "Paint"});
   model.images.push_back({.name = "", .width = 1, .height = 1, .mipCount = 1, .texels = std::vector<std::byte>(4)});
   model.lights.push_back({.name = "Lamp", .intensity = 5.0f});
   model.nodes.push_back({.name = "Root", .localTransform = Translation(1.0f, 2.0f, 3.0f), .light = 0, .children = {1}});
   model.nodes.push_back({.name = "Child", .localTransform = Translation(10.0f, 0.0f, 0.0f), .mesh = 1, .parent = 0});
   model.rootNodes = {0};
   return model;
}

}


TEST_CASE("Splitting a model gives stand-alone assets that refer to each other by id", "[asset][split]") {
   const pk::ImportedModel imported = pk::SplitModel(MakeModel(), s_SourceId, "Robot", {});

   // The model is the source's main asset.
   CHECK(imported.model.id == s_SourceId);
   CHECK(imported.model.asset.name == "Robot");

   REQUIRE(imported.textures.size() == 1);
   REQUIRE(imported.materials.size() == 2);
   REQUIRE(imported.meshes.size() == 2);

   // Keys: by name, by index when unnamed, numbered when a name repeats.
   CHECK(imported.textures[0].key == "Texture/#0");
   CHECK(imported.materials[0].key == "Material/Paint");
   CHECK(imported.materials[1].key == "Material/Paint#1");
   CHECK(imported.meshes[0].key == "Mesh/Body");
   CHECK(imported.meshes[1].key == "Mesh/#1");
   for (const auto& mesh : imported.meshes) {
      CHECK(mesh.id == pk::DeriveAssetId(s_SourceId, mesh.key));
   }

   // References by index become references by id.
   CHECK(imported.materials[0].asset.baseColorTexture == imported.textures[0].id);
   CHECK(imported.meshes[0].asset.submeshes[0].material == imported.materials[0].id);
   CHECK(imported.meshes[1].asset.submeshes[0].material == imported.materials[1].id);
   CHECK_FALSE(imported.meshes[1].asset.submeshes[1].material);
   CHECK(imported.model.asset.nodes[1].mesh == imported.meshes[1].id);
   CHECK_FALSE(imported.model.asset.nodes[0].mesh);
   REQUIRE(imported.model.asset.nodes[0].light);
   CHECK(imported.model.asset.nodes[0].light->intensity == 5.0f);

   // Each mesh has only its own geometry, with its submeshes' offsets moved accordingly.
   const pk::MeshAsset& second = imported.meshes[1].asset;
   CHECK(second.vertices.size() == 6);
   CHECK(second.indices.size() == 6);
   CHECK(second.vertices[0].position[0] == 3.0f);
   CHECK(second.submeshes[1].firstIndex == 3);
   CHECK(second.submeshes[1].baseVertex == 3);
   CHECK(second.vertices[second.submeshes[1].baseVertex].position[0] == 6.0f);
}


TEST_CASE("Import settings scale the model and can leave out its lights", "[asset][split]") {
   const pk::ImportedModel imported = pk::SplitModel(MakeModel(), s_SourceId, "Robot", {.scale = 0.5f, .isLightImportEnabled = false});
   const pk::ModelAsset& model = imported.model.asset;

   CHECK_FALSE(model.nodes[0].light);
   // Only the root is scaled; the child is relative to it.
   CHECK(rtm::vector_get_x(model.nodes[0].localTransform.translation) == 0.5f);
   CHECK(rtm::vector_get_x(model.nodes[0].localTransform.scale) == 0.5f);
   CHECK(rtm::vector_get_x(model.nodes[1].localTransform.translation) == 10.0f);
   CHECK(rtm::vector_get_x(model.nodes[1].localTransform.scale) == 1.0f);
}
