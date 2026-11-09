# Unit tests, built with Catch2.
#
# Tests cover engine code that can run without a GPU or window, such as math and data
# layout. Run them with ctest from the build directory, or run PikzelTests directly.

add_executable(PikzelTests)

target_sources(
   PikzelTests
   PRIVATE
      LogListener.cpp
      TemporaryDirectory.h
      Asset/AssetDatabaseTests.cpp
      Asset/AssetFileTests.cpp
      Asset/AssetIdTests.cpp
      Asset/AssetManagerTests.cpp
      Asset/GltfImporterTests.cpp
      Asset/ImageTests.cpp
      Asset/ModelSplitterTests.cpp
      Asset/ProjectSettingsTests.cpp
      Renderer/CameraTests.cpp
      Renderer/FrustumTests.cpp
      Renderer/GpuLightTests.cpp
      Renderer/ShadowCascadesTests.cpp
      Renderer/ShaderTypesTests.cpp
      Scene/ComponentRegistryTests.cpp
      Scene/EntitySnapshotTests.cpp
      Scene/SceneSerializerTests.cpp
      Scene/SceneTests.cpp
)

# Shared test helpers, such as TemporaryDirectory.h, are included by name from here.
target_include_directories(PikzelTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

target_link_libraries(PikzelTests PRIVATE Pikzel::Pikzel Catch2::Catch2WithMain)

pikzel_set_compile_options(PikzelTests)
set_target_properties(PikzelTests PROPERTIES FOLDER "Tests")

include(Catch)
catch_discover_tests(PikzelTests)
