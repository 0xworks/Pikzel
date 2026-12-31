# Unit tests, built with Catch2.
#
# Tests cover engine code that can run without a GPU or window, such as math and data
# layout. The few that need a GPU, such as the white furnace test of the shading, skip
# themselves without one. Run them with ctest from the build directory, or run PikzelTests
# directly.

add_executable(PikzelTests)

target_sources(
   PikzelTests
   PRIVATE
      LogListener.cpp
      TemporaryDirectory.h
      AI/SightTests.cpp
      AI/SteeringTests.cpp
      Animation/AnimationGraphTests.cpp
      Animation/BlendTests.cpp
      Animation/BlendSpaceTests.cpp
      Animation/BoneMaskTests.cpp
      Animation/AnimationIKTests.cpp
      Animation/ClipTests.cpp
      Animation/ClipContactsTests.cpp
      Animation/CurvesTests.cpp
      Animation/InertializationTests.cpp
      Animation/JiggleChainTests.cpp
      Animation/PlaybackTests.cpp
      Animation/RetargetTests.cpp
      Animation/MirrorTests.cpp
      Animation/MotionWarpingTests.cpp
      Animation/RootMotionTests.cpp
      Animation/SkeletonTests.cpp
      Animation/StateMachineTests.cpp
      Asset/AnimationChannelTests.cpp
      Asset/AssetDatabaseTests.cpp
      Asset/AssetFileTests.cpp
      Asset/AssetManagerTests.cpp
      Asset/BoneMaskFileTests.cpp
      Asset/CollisionCookingTests.cpp
      Asset/FbxImporterTests.cpp
      Asset/ExecutableIconTests.cpp
      Asset/GltfImporterTests.cpp
      Asset/ImageTests.cpp
      Asset/MaterialFileTests.cpp
      Asset/MeshOptimizationTests.cpp
      Asset/ModelSplitterTests.cpp
      Asset/PrimitiveMeshesTests.cpp
      Asset/ProjectSettingsTests.cpp
      Asset/RagdollFileTests.cpp
      Asset/RagdollFittingTests.cpp
      Asset/TextureCompressionTests.cpp
      Audio/AudioImportTests.cpp
      Audio/MixerTests.cpp
      Audio/SpatialisationTests.cpp
      Audio/WavFile.h
      Core/AssertTests.cpp
      Core/EulerAnglesTests.cpp
      Core/FilesystemTests.cpp
      Core/FieldSerializationTests.cpp
      Core/GuidTests.cpp
      Core/JobPoolTests.cpp
      Core/JsonTextTests.cpp
      Core/PackFileTests.cpp
      Game/GameFilesTests.cpp
      Game/GamePackageTests.cpp
      Game/GameSessionTests.cpp
      Gameplay/GameplayTestUtils.h
      Gameplay/PlayerCharacterTests.cpp
      Gameplay/ThirdPersonCameraTests.cpp
      Gameplay/TriggerTests.cpp
      Graph/GraphAlgorithmsTests.cpp
      Graph/GraphSerializerTests.cpp
      Graph/GraphTests.cpp
      Graph/GraphValidationTests.cpp
      Graph/MathCompilerTests.cpp
      Graph/NodeRegistryTests.cpp
      Graph/PinListTests.cpp
      IK/AimIKTests.cpp
      IK/CcdTests.cpp
      IK/DlsTests.cpp
      IK/FabrikTests.cpp
      IK/IKChainTests.cpp
      IK/JointLimitTests.cpp
      IK/TwoBoneIKTests.cpp
      Input/InputCodesTests.cpp
      Input/InputMapTests.cpp
      Input/InputStateTests.cpp
      Physics/CharacterControllerTests.cpp
      Physics/DynamicCharacterTests.cpp
      Physics/CharacterMovementComparisonTests.cpp
      Physics/CollisionLayerTests.cpp
      Physics/CollisionMeshTests.cpp
      Physics/FitColliderTests.cpp
      Physics/JointTests.cpp
      Physics/PhysicsTestUtils.h
      Physics/PhysicsEventTests.cpp
      Physics/PhysicsThreadingTests.cpp
      Physics/PhysicsWorldTests.cpp
      Physics/PrimitiveColliderTests.cpp
      Physics/RagdollPhysicsTests.cpp
      Renderer/AtmosphereTests.cpp
      Renderer/AutoExposureTests.cpp
      Renderer/CameraTests.cpp
      Renderer/DescriptorSetRecyclerTests.cpp
      Renderer/FrustumTests.cpp
      Renderer/GpuLightTests.cpp
      Renderer/LightClustersTests.cpp
      Renderer/LightSelectionTests.cpp
      Renderer/MaterialFeaturesTests.cpp
      Renderer/MultisampleTests.cpp
      Renderer/PbrFurnaceTests.cpp
      Renderer/LevelOfDetailTests.cpp
      Renderer/ShadowCascadesTests.cpp
      Renderer/RenderQualityTests.cpp
      Renderer/SceneRendererTests.cpp
      Renderer/SceneViewTests.cpp
      Renderer/ShaderTypesTests.cpp
      Scene/AnimationThreadingTests.cpp
      Scene/AssetReferenceTests.cpp
      Scene/AudioSystemTests.cpp
      Scene/CameraSystemTests.cpp
      Scene/ComponentRegistryTests.cpp
      Scene/EntityReferenceTests.cpp
      Scene/EntitySnapshotTests.cpp
      Scene/MeshBoundsTests.cpp
      Scene/PrefabTests.cpp
      Scene/FootPlacementTests.cpp
      Scene/JiggleSystemTests.cpp
      Scene/RagdollSystemTests.cpp
      Scene/SceneMigrationTests.cpp
      Scene/SceneSerializerTests.cpp
      Scene/SceneTests.cpp
      Scene/WorldTests.cpp
      Scripting/ScriptComponentTests.cpp
      Scripting/ScriptFieldTests.cpp
      Scripting/ScriptHierarchyTests.cpp
      Scripting/ScriptHostTests.cpp
      Scripting/ScriptPhysicsTests.cpp
      Scripting/ScriptReloadTests.cpp
      Scripting/ScriptSaveDataTests.cpp
      Scripting/ScriptSystemTests.cpp
      Scripting/ScriptTestUtils.h
      Tools/ContentTestUtils.h
      Tools/ContentValidationTests.cpp
      Tools/InputScriptTests.cpp
      Tools/SceneContentTests.cpp
      Tools/ScreenshotRendererTests.cpp
      Tools/StateTraceTests.cpp
      UI/FontTests.cpp
      UI/TestFont.h
      UI/TextLayoutTests.cpp
      UI/UiDrawListTests.cpp
      UI/UiWidgetTests.cpp
)

# How the sanitizers report, in builds that have them (see PKZL_ENABLE_SANITIZERS).
if(PKZL_ENABLE_SANITIZERS)
   target_sources(PikzelTests PRIVATE SanitizerOptions.cpp)
endif()

# The math nodes live with the NodeGraph example, which edits graphs of them; the graph tests
# compile the same files (see examples/NodeGraph/MathNodes.h).
target_sources(
   PikzelTests
   PRIVATE
      "${PROJECT_SOURCE_DIR}/examples/NodeGraph/MathCompiler.h"
      "${PROJECT_SOURCE_DIR}/examples/NodeGraph/MathCompiler.cpp"
      "${PROJECT_SOURCE_DIR}/examples/NodeGraph/MathNodes.h"
      "${PROJECT_SOURCE_DIR}/examples/NodeGraph/MathNodes.cpp"
      "${PROJECT_SOURCE_DIR}/examples/NodeGraph/TestNodes.h"
)

# The parts of PikzelContent and PikzelRun, which are programs, so the tests compile their files too.
target_sources(
   PikzelTests
   PRIVATE
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/ContentEdit.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/ContentEdit.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/ContentLookup.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/ContentLookup.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/Description.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/Description.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/FieldPath.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/FieldPath.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/GraphContent.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/GraphContent.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/GraphPlacement.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/GraphPlacement.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/MaterialContent.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/MaterialContent.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/SceneContent.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/SceneContent.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/Validation.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelContent/Validation.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelRun/InputScript.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelRun/InputScript.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelRun/ScreenshotRenderer.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelRun/ScreenshotRenderer.h"
      "${PROJECT_SOURCE_DIR}/tools/PikzelRun/StateTrace.cpp"
      "${PROJECT_SOURCE_DIR}/tools/PikzelRun/StateTrace.h"
)
target_include_directories(PikzelTests PRIVATE "${PROJECT_SOURCE_DIR}/tools")

# The editor's undo, entity and prefab edits, compile queue and auto-save, which need no window (see PikzelEdCore in
# src/PikzelEd/CMakeLists.txt). Left out when the editor is not built.
if(TARGET Pikzel::PikzelEdCore)
   target_sources(
      PikzelTests
      PRIVATE
         Editor/AssetCompileQueueTests.cpp
         Editor/AutosaveTests.cpp
         Editor/DocumentFileTests.cpp
         Editor/EditorTestUtils.h
         Editor/EntityClipboardTests.cpp
         Editor/EntityEditsTests.cpp
         Editor/EntityFramingTests.cpp
         Editor/EntityIconsTests.cpp
         Editor/EntityPickingTests.cpp
         Editor/EntitySelectionTests.cpp
         Editor/GroupTransformTests.cpp
         Editor/HierarchySearchTests.cpp
         Editor/MultiEditTests.cpp
         Editor/PrefabEditsTests.cpp
         Editor/SnapshotHistoryTests.cpp
         Editor/UndoHistoryTests.cpp
   )
   target_link_libraries(PikzelTests PRIVATE Pikzel::PikzelEdCore)
endif()

# Shared test helpers, such as TemporaryDirectory.h, are included by name from here, and the
# math nodes from the example's directory.
target_include_directories(PikzelTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/examples/NodeGraph")

# The graph migration tests write migrations, which work on saved JSON (see GraphMigration.h).
# bc7decomp and meshoptimizer are for checking compiled textures and meshes.
target_link_libraries(PikzelTests PRIVATE Pikzel::PikzelAssetPipeline Catch2::Catch2WithMain nlohmann_json::nlohmann_json bc7enc::bc7decomp meshoptimizer::meshoptimizer)

# The generated C# component wrappers are checked against a fresh generation (see
# ScriptComponentTests.cpp), so the test reads the checked-in file from the source tree.
target_compile_definitions(PikzelTests PRIVATE PKZL_SOURCE_DIRECTORY="${PROJECT_SOURCE_DIR}")

# The white furnace test's shader imports the engine's Pbr module (see PbrFurnaceTests.cpp).
pikzel_add_shader(
   PikzelTests Renderer/Shaders/PbrFurnace.slang
   ENTRY_POINTS IntegrateFurnace
   INCLUDE_DIRECTORIES "${PROJECT_SOURCE_DIR}/src/Pikzel/Renderer/Shaders"
)

# The multisampling tests draw with their own small shader (see MultisampleTests.cpp).
pikzel_add_shader(PikzelTests Renderer/Shaders/Multisample.slang ENTRY_POINTS VertexMain FragmentMain)

pikzel_set_compile_options(PikzelTests)
pikzel_use_precompiled_headers(PikzelTests <catch2/catch_test_macros.hpp>)
set_target_properties(PikzelTests PROPERTIES FOLDER "Tests")

# A small game script assembly for the scripting tests, set up as a game's is, built into the
# TestScripts directory next to the test program.
pikzel_add_dotnet_project(
   PikzelTestScripts
   PROJECT "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/TestScripts/TestScripts.csproj"
   OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/TestScripts"
   SOURCES
      "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/TestScripts/TestScripts.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/TestScripts/PhysicsTestScripts.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/TestScripts/FieldTestScripts.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/TestScripts/ComponentTestScripts.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/TestScripts/TimeTestScripts.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/TestScripts/HierarchyTestScripts.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/TestScripts/UiTestScripts.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/TestScripts/SaveTestScripts.cs"
   PROPERTIES "PikzelManagedDirectory=${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Managed"
   DEPENDS PikzelManaged
)
set_target_properties(PikzelTestScripts PROPERTIES FOLDER "Tests")
add_dependencies(PikzelTests PikzelTestScripts)

# Two builds of one script assembly, before and after an edit, for the hot reload tests: both are
# named ReloadScripts, and each is built into a directory of its own.
foreach(version IN ITEMS V1 V2)
   pikzel_add_dotnet_project(
      PikzelReloadScripts${version}
      PROJECT "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/ReloadScripts/${version}/ReloadScripts${version}.csproj"
      OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/TestScripts/Reload${version}"
      SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/Scripting/ReloadScripts/${version}/ReloadScripts.cs"
      PROPERTIES "PikzelManagedDirectory=${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Managed"
      DEPENDS PikzelManaged
   )
   set_target_properties(PikzelReloadScripts${version} PROPERTIES FOLDER "Tests")
   add_dependencies(PikzelTests PikzelReloadScripts${version})
endforeach()

include(Catch)
# The job system's tests are discovered apart from the others so that they can have a timeout: a
# scheduler bug shows as a deadlock, which would otherwise hang ctest rather than fail.
catch_discover_tests(PikzelTests TEST_SPEC "~[jobs]")
catch_discover_tests(PikzelTests TEST_SPEC "[jobs]" PROPERTIES TIMEOUT 60)
