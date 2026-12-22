# The Pikzel engine runtime library.
#
# Built as a static library: there is no DLL boundary to manage, so no export macros,
# and the linker can discard anything a given program does not use.
#
# Source files are listed explicitly (no globbing) so that adding or removing a file is
# a visible change, and CMake re-configures reliably when it happens.

add_library(Pikzel STATIC)
add_library(Pikzel::Pikzel ALIAS Pikzel)

target_sources(
   Pikzel
   PRIVATE
      Animation/AnimationGraph.h
      Animation/AnimationGraph.cpp
      Animation/AnimationGraphInstance.h
      Animation/AnimationGraphInstance.cpp
      Animation/AnimationIK.h
      Animation/AnimationIK.cpp
      Animation/AnimationNodes.h
      Animation/AnimationNodes.cpp
      Animation/Blend.h
      Animation/Blend.cpp
      Animation/BlendSpace.h
      Animation/BlendSpace.cpp
      Animation/BoneMask.h
      Animation/BoneMask.cpp
      Animation/Clip.h
      Animation/ClipContacts.h
      Animation/ClipContacts.cpp
      Animation/Clip.cpp
      Animation/Inertialization.h
      Animation/Inertialization.cpp
      Animation/Playback.h
      Animation/Playback.cpp
      Animation/Mirror.h
      Animation/Mirror.cpp
      Animation/MotionWarping.h
      Animation/MotionWarping.cpp
      Animation/RootMotion.h
      Animation/RootMotion.cpp
      Animation/JiggleChain.h
      Animation/JiggleChain.cpp
      Animation/Retarget.h
      Animation/Retarget.cpp
      Animation/Skeleton.h
      Animation/Skeleton.cpp

      Asset/AssetDatabase.h
      Asset/AssetDatabase.cpp
      Asset/AssetFile.h
      Asset/AssetFile.cpp
      Asset/AssetId.h
      Asset/AssetManager.h
      Asset/AssetManager.cpp
      Asset/AssetTypes.h
      Asset/AssetTypes.cpp
      Asset/AudioImport.h
      Asset/AudioImport.cpp
      Asset/CollisionCooking.h
      Asset/CollisionCooking.cpp
      Asset/FontImport.h
      Asset/FontImport.cpp
      Asset/BoneMaskFile.h
      Asset/BoneMaskFile.cpp
      Asset/FbxImporter.h
      Asset/FbxImporter.cpp
      Asset/GltfImporter.h
      Asset/GltfImporter.cpp
      Asset/Image.h
      Asset/Image.cpp
      Asset/LightType.h
      Asset/MaterialFile.h
      Asset/MaterialFile.cpp
      Asset/MeshOptimization.h
      Asset/MeshOptimization.cpp
      Asset/ModelData.h
      Asset/ModelData.cpp
      Asset/ModelSplitter.h
      Asset/ModelSplitter.cpp
      Asset/PrimitiveMeshes.h
      Asset/PrimitiveMeshes.cpp
      Asset/ProjectSettings.h
      Asset/ProjectSettings.cpp
      Asset/RagdollFile.h
      Asset/RagdollFile.cpp
      Asset/RagdollFitting.h
      Asset/RagdollFitting.cpp
      Asset/Tangents.h
      Asset/Tangents.cpp
      Asset/TextureCompression.h
      Asset/TextureCompression.cpp

      Audio/AudioBus.h
      Audio/AudioClip.h
      Audio/AudioDevice.h
      Audio/AudioDevice.cpp
      Audio/Mixer.h
      Audio/Mixer.cpp
      Audio/Spatialisation.h
      Audio/Spatialisation.cpp
      Audio/SpscQueue.h

      Core/BinaryStream.h
      Core/BinaryStream.cpp
      Core/FieldSerialization.h
      Core/FieldSerialization.cpp
      Core/Filesystem.h
      Core/Filesystem.cpp
      Core/Guid.h
      Core/Guid.cpp
      Core/Id.h
      Core/JobGroup.h
      Core/JobGroup.cpp
      Core/JobPool.h
      Core/JobPool.cpp
      Core/Log.h
      Core/Log.cpp
      Core/MappedFile.h
      Core/MappedFile.cpp
      Core/PackFile.h
      Core/PackFile.cpp
      Core/ParallelFor.h
      Core/Profiler.h
      Core/Reflection.h
      Core/Reflection.cpp

      Game/GameFiles.h
      Game/GameFiles.cpp
      Game/GamePackage.h
      Game/GamePackage.cpp
      Game/GameSession.h
      Game/GameSession.cpp

      Gameplay/GameplaySystems.h
      Gameplay/GameplaySystems.cpp
      Gameplay/PlayerCharacter.h
      Gameplay/PlayerCharacter.cpp
      Gameplay/ThirdPersonCamera.h
      Gameplay/ThirdPersonCamera.cpp
      Gameplay/Triggers.h
      Gameplay/Triggers.cpp

      Graph/Diagnostic.h
      Graph/Diagnostic.cpp
      Graph/Graph.h
      Graph/Graph.cpp
      Graph/GraphAlgorithms.h
      Graph/GraphAlgorithms.cpp
      Graph/GraphMigration.h
      Graph/GraphMigration.cpp
      Graph/GraphSerializer.h
      Graph/GraphSerializer.cpp
      Graph/GraphValidation.h
      Graph/GraphValidation.cpp
      Graph/NodeRegistry.h
      Graph/NodeRegistry.cpp

      IK/AimIK.h
      IK/AimIK.cpp
      IK/Ccd.h
      IK/Ccd.cpp
      IK/Dls.h
      IK/Dls.cpp
      IK/Fabrik.h
      IK/Fabrik.cpp
      IK/IKChain.h
      IK/IKChain.cpp
      IK/IKMath.h
      IK/IKMath.cpp
      IK/JointLimits.h
      IK/JointLimits.cpp
      IK/TwoBoneIK.h
      IK/TwoBoneIK.cpp

      Input/InputCodes.h
      Input/InputCodes.cpp
      Input/InputMap.h
      Input/InputMap.cpp
      Input/InputSerialization.h
      Input/InputSerialization.cpp
      Input/InputState.h
      Input/InputState.cpp

      Physics/Box3DConversions.h
      Physics/Box3DJoints.h
      Physics/Box3DJoints.cpp
      Physics/CollisionFilters.h
      Physics/CollisionLayers.h
      Physics/CollisionLayers.cpp
      Physics/CollisionMesh.h
      Physics/CollisionMesh.cpp
      Physics/KinematicCharacterMover.h
      Physics/KinematicCharacterMover.cpp
      Physics/CharacterGround.h
      Physics/CharacterGround.cpp
      Physics/DynamicCharacterMover.h
      Physics/DynamicCharacterMover.cpp
      Physics/PhysicsComponents.h
      Physics/PhysicsComponents.cpp
      Physics/PhysicsEvents.h
      Physics/PhysicsWorld.h
      Physics/PhysicsWorld.cpp
      Physics/RagdollDefinition.h
      Physics/RagdollDefinition.cpp

      Platform/Process.h
      Platform/Process.cpp
      Platform/Window.h
      Platform/Window.cpp

      Renderer/Atmosphere.h
      Renderer/Atmosphere.cpp
      Renderer/AutoExposure.h
      Renderer/AutoExposure.cpp
      Renderer/Buffer.h
      Renderer/Buffer.cpp
      Renderer/Camera.h
      Renderer/Camera.cpp
      Renderer/Color.h
      Renderer/Color.cpp
      Renderer/CommandList.h
      Renderer/CommandList.cpp
      Renderer/CompareOp.h
      Renderer/DescriptorPool.h
      Renderer/DescriptorPool.cpp
      Renderer/DebugLine.h
      Renderer/DescriptorSet.h
      Renderer/DescriptorSet.cpp
      Renderer/DescriptorSetRecycler.h
      Renderer/DescriptorSetRecycler.cpp
      Renderer/EnvironmentMaps.h
      Renderer/EnvironmentMaps.cpp
      Renderer/Exposure.h
      Renderer/Format.h
      Renderer/Frustum.h
      Renderer/Frustum.cpp
      Renderer/GpuAssets.h
      Renderer/GpuAssets.cpp
      Renderer/GpuLight.h
      Renderer/GpuLight.cpp
      Renderer/GpuProfiler.h
      Renderer/GraphicsDevice.h
      Renderer/GraphicsDevice.cpp
      Renderer/Nri.h
      Renderer/Nri.cpp
      Renderer/Pipeline.h
      Renderer/Pipeline.cpp
      Renderer/Sampler.h
      Renderer/Sampler.cpp
      Renderer/SceneRenderer.h
      Renderer/SceneRenderer.cpp
      Renderer/RenderQuality.h
      Renderer/RenderQuality.cpp
      Renderer/SceneView.h
      Renderer/SceneView.cpp
      Renderer/Shader.h
      Renderer/Shader.cpp
      Renderer/ShaderTypes.h
      Renderer/ShaderTypes.cpp
      Renderer/LevelOfDetail.h
      Renderer/LevelOfDetail.cpp
      Renderer/ShadowCascades.h
      Renderer/ShadowCascades.cpp
      Renderer/SwapChain.h
      Renderer/SwapChain.cpp
      Renderer/Texture.h
      Renderer/Texture.cpp
      Renderer/UiRenderer.h
      Renderer/UiRenderer.cpp

      Scene/AnimationSystem.h
      Scene/AnimationSystem.cpp
      Scene/AssetReferences.h
      Scene/AssetReferences.cpp
      Scene/AudioSystem.h
      Scene/AudioSystem.cpp
      Scene/CameraSystem.h
      Scene/CameraSystem.cpp
      Scene/ComponentRegistry.h
      Scene/ComponentRegistry.cpp
      Scene/Components/Animator.h
      Scene/Components/Animator.cpp
      Scene/Components/AudioEmitter.h
      Scene/Components/AudioListener.h
      Scene/Components/Camera.h
      Scene/Components/FootPlacement.h
      Scene/Components/JiggleBones.h
      Scene/Components/Camera.cpp
      Scene/Components/SkyLight.h
      Scene/Components/Identity.h
      Scene/Components/Light.h
      Scene/Components/MeshInstance.h
      Scene/Components/Prefab.h
      Scene/Components/Ragdoll.h
      Scene/Components/SkeletonPose.h
      Scene/Components/Socket.h
      Scene/Components/Transform.h
      Scene/Components/Transform.cpp
      Scene/Entity.h
      Scene/Entity.cpp
      Scene/EntityReferences.h
      Scene/EntityReferences.cpp
      Scene/EntitySnapshot.h
      Scene/EntitySnapshot.cpp
      Scene/GameplaySystem.h
      Scene/CollisionMeshSystem.h
      Scene/CollisionMeshSystem.cpp
      Scene/MeshBounds.h
      Scene/MeshBounds.cpp
      Scene/ModelInstantiation.h
      Scene/ModelInstantiation.cpp
      Scene/Prefab.h
      Scene/Prefab.cpp
      Scene/PrefabLibrary.h
      Scene/PrefabLibrary.cpp
      Scene/PrimitiveInstantiation.h
      Scene/PrimitiveInstantiation.cpp
      Scene/FootPlacementSystem.h
      Scene/FootPlacementSystem.cpp
      Scene/JiggleSystem.h
      Scene/JiggleSystem.cpp
      Scene/IKJointLimits.h
      Scene/IKJointLimits.cpp
      Scene/RagdollSystem.h
      Scene/RagdollSystem.cpp
      Scene/Scene.h
      Scene/Scene.cpp
      Scene/SceneComponents.h
      Scene/SceneComponents.cpp
      Scene/SceneSerializer.h
      Scene/SceneSerializer.cpp
      Scene/World.h
      Scene/World.cpp

      Scripting/ScriptApi.h
      Scripting/ScriptApi.cpp
      Scripting/ScriptBuilder.h
      Scripting/ScriptBuilder.cpp
      Scripting/ScriptComponentApi.cpp
      Scripting/ScriptComponentGenerator.cpp
      Scripting/ScriptComponents.h
      Scripting/ScriptComponents.cpp
      Scripting/ScriptFields.h
      Scripting/ScriptFields.cpp
      Scripting/ScriptHost.h
      Scripting/ScriptHost.cpp
      Scripting/ScriptInterop.h
      Scripting/ScriptPhysicsApi.cpp
      Scripting/ScriptSkeletonApi.cpp
      Scripting/ScriptUiApi.cpp
      Scripting/ScriptSystem.h
      Scripting/ScriptSystem.cpp

      UI/DefaultFont.h
      UI/DefaultFont.cpp
      UI/Font.h
      UI/Font.cpp
      UI/TextLayout.h
      UI/TextLayout.cpp
      UI/UiContext.h
      UI/UiContext.cpp
      UI/UiDrawList.h
      UI/UiDrawList.cpp
      UI/UiInputActions.h
      UI/UiInputActions.cpp
)

# The renderer's shaders. They are compiled into the shared runtime output directory's
# Shaders folder, next to every executable, so any program linking the engine finds them.
pikzel_add_shader(Pikzel Renderer/Shaders/Model.slang ENTRY_POINTS VertexMain FragmentMain PlainFragmentMain ShadowVertexMain ShadowFragmentMain PickFragmentMain)
pikzel_add_shader(Pikzel Renderer/Shaders/Skybox.slang ENTRY_POINTS VertexMain FragmentMain AtmosphereFragmentMain)
pikzel_add_shader(Pikzel Renderer/Shaders/AtmosphereLuts.slang ENTRY_POINTS TransmittanceLut MultipleScatteringLut SkyViewLut)
pikzel_add_shader(Pikzel Renderer/Shaders/Skinning.slang ENTRY_POINTS ComputeMain)
pikzel_add_shader(Pikzel Renderer/Shaders/Lines.slang ENTRY_POINTS VertexMain FragmentMain)
pikzel_add_shader(Pikzel Renderer/Shaders/ToneMap.slang ENTRY_POINTS VertexMain FragmentMain)
pikzel_add_shader(Pikzel Renderer/Shaders/Bloom.slang ENTRY_POINTS DownsampleFirst Downsample Upsample)
pikzel_add_shader(Pikzel Renderer/Shaders/ExposureHistogram.slang ENTRY_POINTS Clear Accumulate)
pikzel_add_shader(Pikzel Renderer/Shaders/GtaoDepth.slang ENTRY_POINTS LinearizeDepth DownsampleDepth)
pikzel_add_shader(Pikzel Renderer/Shaders/Gtao.slang ENTRY_POINTS HorizonSearch Denoise)
pikzel_add_shader(Pikzel Renderer/Shaders/Ui.slang ENTRY_POINTS VertexMain FragmentMain)
pikzel_add_shader(Pikzel Renderer/Shaders/Ibl.slang ENTRY_POINTS EquirectangularToCube HemisphereToCube AtmosphereToCube DownsampleCube PrefilterSpecular ConvolveIrradiance IntegrateBrdf)

# The engine's fonts and their licences (see Resources/Fonts/README.md) go in a Fonts folder in the
# shared runtime output directory, next to every executable, where UI/DefaultFont.cpp looks for
# them. PikzelImGui copies the editor's fonts into the same folder. The licence must be
# distributed with the font, so a packaged game has both.
set(engineFonts NotoSans-Regular.ttf NotoSans-OFL.txt)
list(TRANSFORM engineFonts PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Fonts/" OUTPUT_VARIABLE engineFontSources)
add_custom_command(
   TARGET Pikzel POST_BUILD
   COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Fonts"
   COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${engineFontSources} "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Fonts"
   VERBATIM
)

# What a packaged game needs of the engine (see cmake/PlayerFiles.cmake): its shaders and fonts.
get_target_property(engineShaders Pikzel PKZL_SHADER_FILES)
list(TRANSFORM engineFonts PREPEND "Fonts/")
pikzel_add_player_files(${engineShaders} ${engineFonts})

# Imported by the shaders above (slangc finds them next to the importing file, and its
# depfile rebuilds their outputs when they change). Listed only so that they show in IDEs.
target_sources(Pikzel PRIVATE Renderer/Shaders/Pbr.slang Renderer/Shaders/GridPattern.slang Renderer/Shaders/Atmosphere.slang)
set_source_files_properties(Renderer/Shaders/Pbr.slang Renderer/Shaders/GridPattern.slang Renderer/Shaders/Atmosphere.slang PROPERTIES HEADER_FILE_ONLY ON)

# Engine headers are included by their path from src, e.g. "Pikzel/Core/Log.h".
target_include_directories(Pikzel PUBLIC "${PROJECT_SOURCE_DIR}/src")

# spdlog is PUBLIC because the logging macros in Log.h expand to spdlog calls.
# RTM is PUBLIC because it is the engine's math library, used directly in public headers.
# EnTT is PUBLIC because Scene's component functions are templates that call into it; no
# engine interface exposes EnTT types (see Scene/Scene.h).
# NRI and GLFW are PRIVATE: they are implementation details of the renderer and Window,
# and the engine's public headers do not include them (see Renderer/Nri.h). Likewise
# fastgltf, ufbx, stb_image, stb_truetype, dds-ktx and MikkTSpace are details of the asset importers, which produce
# engine types, meshoptimizer, bc7enc and stb_dxt are details of what the asset database does to
# them, nlohmann/json is a detail of the serializers (see
# Core/FieldSerialization.h), and Box3D is a detail of the physics subsystem (see
# Physics/PhysicsWorld.h). nethost, which finds the .NET runtime, is a detail of the script host
# (see Scripting/ScriptHost.h). miniaudio is a detail of the audio device and the audio importer
# (see Audio/AudioDevice.h).
target_link_libraries(
   Pikzel
   PUBLIC
      spdlog::spdlog
      rtm::rtm
      EnTT::EnTT
   PRIVATE
      NRI
      glfw
      fastgltf::fastgltf
      ufbx::ufbx
      stb::stb
      ddsktx::ddsktx
      mikktspace::mikktspace
      meshoptimizer::meshoptimizer
      bc7enc::bc7enc
      nlohmann_json::nlohmann_json
      box3d::box3d
      Dotnet::nethost
      miniaudio::miniaudio
)

# Finding the user's local application data folder (Filesystem::GetUserDataDirectory) uses the
# shell's known folders, and frees the path it returns with COM's allocator.
if(WIN32)
   target_link_libraries(Pikzel PRIVATE shell32 ole32)
endif()

# The Vulkan binding offsets are defined once, in cmake/Shaders.cmake, and shared with
# the shader compiler.
target_compile_definitions(
   Pikzel
   PRIVATE
      PKZL_VK_BINDING_OFFSET_SAMPLER=${PKZL_VK_BINDING_OFFSET_SAMPLER}
      PKZL_VK_BINDING_OFFSET_CONSTANT_BUFFER=${PKZL_VK_BINDING_OFFSET_CONSTANT_BUFFER}
      PKZL_VK_BINDING_OFFSET_READ_WRITE=${PKZL_VK_BINDING_OFFSET_READ_WRITE}
      PKZL_VK_BINDING_OFFSET_SHADER_RESOURCE=${PKZL_VK_BINDING_OFFSET_SHADER_RESOURCE}
      $<$<BOOL:${PKZL_ENABLE_D3D12}>:PKZL_HAS_D3D12>
)

# Profiling (see Core/Profiler.h and docs/Profiling.md). PKZL_ENABLE_PROFILING is PUBLIC, and so
# is Tracy, because the PKZL_PROFILE_* macros are used by programs too (the editor marks its
# frames) and expand to Tracy calls there. The GPU profiler is only compiled when it is used.
if(PKZL_ENABLE_PROFILING)
   target_sources(Pikzel PRIVATE Renderer/GpuProfiler.cpp)
   target_compile_definitions(Pikzel PUBLIC PKZL_ENABLE_PROFILING)
   target_link_libraries(Pikzel PUBLIC Tracy::TracyClient)
endif()

# The managed assembly is loaded at run time, not linked, so the engine does not depend on it:
# the programs that run scripts (the editor, PikzelRun, the tests) do. It could not be the other way
# round, as building the managed assembly runs PikzelScriptComponents, which links the engine.

pikzel_set_compile_options(Pikzel)
pikzel_use_precompiled_headers(Pikzel)
set_target_properties(Pikzel PROPERTIES FOLDER "Engine")
