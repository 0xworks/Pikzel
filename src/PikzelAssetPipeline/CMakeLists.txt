# PikzelAssetPipeline: turning source assets into what the runtime loads, and a project into a game.
#
# It holds the importers (glTF, FBX, images, audio), what is done to assets as they are compiled
# (compressing textures, optimising meshes, cooking collision), the asset database that drives them,
# and packaging. The editor and the command-line tools link it.
#
# It is a library of its own, rather than part of the engine, so that a game cannot depend on it:
# the player links only the engine, which loads compiled assets, and carries neither this code nor
# the libraries behind it. The dependency runs one way. This library uses the engine's types (the
# assets it makes are the ones the engine loads), and the engine never includes it.
#
# Sources are included by their path from src, e.g. "PikzelAssetPipeline/AssetDatabase.h", like the
# engine's. It needs no window or graphics device.

add_library(PikzelAssetPipeline STATIC)
add_library(Pikzel::PikzelAssetPipeline ALIAS PikzelAssetPipeline)

target_sources(
   PikzelAssetPipeline
   PRIVATE
      AssetDatabase.h
      AssetDatabase.cpp
      AudioImport.h
      AudioImport.cpp
      BoneMaskFile.h
      BoneMaskFile.cpp
      CollisionCooking.h
      CollisionCooking.cpp
      ExecutableIcon.h
      ExecutableIcon.cpp
      FbxImporter.h
      FbxImporter.cpp
      GamePackage.h
      GamePackage.cpp
      GltfImporter.h
      GltfImporter.cpp
      ImageFile.h
      ImageFile.cpp
      MaterialFile.h
      MaterialFile.cpp
      MeshOptimization.h
      MeshOptimization.cpp
      ModelSplitter.h
      ModelSplitter.cpp
      ProjectGuide.h
      ProjectGuide.cpp
      RagdollFile.h
      RagdollFile.cpp
      SceneDependencies.h
      SceneDependencies.cpp
      TextureCompression.h
      TextureCompression.cpp
)

target_include_directories(PikzelAssetPipeline PUBLIC "${PROJECT_SOURCE_DIR}/src")

# The engine is PUBLIC, as the headers here use its types. The rest are details of the source files
# that use them, and no header here includes them: fastgltf, ufbx, stb_image and dds-ktx read files,
# miniaudio decodes sounds, meshoptimizer, bc7enc and stb_dxt process what was read, and
# nlohmann/json reads and writes the .meta files and the editor's own asset files.
target_link_libraries(
   PikzelAssetPipeline
   PUBLIC
      Pikzel::Pikzel
   PRIVATE
      fastgltf::fastgltf
      ufbx::ufbx
      stb::stb
      ddsktx::ddsktx
      miniaudio::miniaudio
      meshoptimizer::meshoptimizer
      bc7enc::bc7enc
      nlohmann_json::nlohmann_json
)

pikzel_set_compile_options(PikzelAssetPipeline)
pikzel_use_precompiled_headers(PikzelAssetPipeline)
set_target_properties(PikzelAssetPipeline PROPERTIES FOLDER "Engine")
