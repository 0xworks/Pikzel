# Third-party dependencies.
#
# Dependencies are fetched from source with FetchContent and built as part of the project.
# This keeps the build self-contained: a fresh clone needs only CMake and a C++23 compiler,
# with no package manager to install or configure. The trade-off is a slower first
# configure, and every dependency must be pinned to an exact release tag here.
#
# Add new dependencies sparingly, and only with a clear justification (see AGENTS.md).
#
# A dependency that ends up in the player needs its licence shipped with every game: add it with
# pikzel_add_third_party_notice (see ThirdPartyNotices.cmake). One that only PikzelAssetPipeline, the
# editor or the tests link does not, as a game never contains it.

include(FetchContent)

# spdlog: logging.
#
# spdlog is configured to format with std::format instead of its bundled copy of fmt, so
# the engine uses a single formatting library. A custom type then needs only one
# std::formatter specialisation to work with both logging and std::format elsewhere.
# The cost is fmt-only extras such as named arguments, fmt::join and spdlog's bin_to_hex.
# spdlog exports the resulting SPDLOG_USE_STD_FORMAT definition as a PUBLIC compile
# definition, so everything linking spdlog agrees on the setting.
set(SPDLOG_USE_STD_FORMAT ON)

FetchContent_Declare(
   spdlog
   GIT_REPOSITORY https://github.com/gabime/spdlog.git
   GIT_TAG v1.15.3
   GIT_SHALLOW TRUE
   SYSTEM
)

# GLFW: windowing and input.
#
# Only the library is needed; its docs, tests and examples are switched off.
set(GLFW_BUILD_DOCS OFF)
set(GLFW_BUILD_TESTS OFF)
set(GLFW_BUILD_EXAMPLES OFF)
set(GLFW_INSTALL OFF)

FetchContent_Declare(
   glfw
   GIT_REPOSITORY https://github.com/glfw/glfw.git
   GIT_TAG 3.4
   GIT_SHALLOW TRUE
   SYSTEM
)

# NVIDIA NRI: graphics API abstraction.
#
# NRI is built as a static library. The Vulkan backend is always enabled: Vulkan runs on
# every desktop platform the engine targets, and Slang compiles shaders to SPIR-V with no
# extra tools. On Windows the D3D12 backend can be added with PKZL_ENABLE_D3D12 (see the
# top-level CMakeLists.txt). Both backends are then linked in, and the program picks one
# when it creates its GraphicsDevice.
#
# NRI fetches the Vulkan headers itself, so the Vulkan SDK is not needed to build. At run
# time the Vulkan loader (vulkan-1.dll / libvulkan.so) comes with the GPU driver; the SDK
# is only needed for the Vulkan validation layers. D3D12 comes with Windows and its
# headers with the Windows SDK.
#
# These are cache entries, rather than plain variables, because NRI declares most of them
# with cmake_dependent_option, which reads the cache. FORCE is used for the D3D12 settings
# so that toggling PKZL_ENABLE_D3D12 in an existing build directory takes effect.
set(NRI_STATIC_LIBRARY ON CACHE BOOL "")
set(NRI_ENABLE_VK_SUPPORT ON CACHE BOOL "")
set(NRI_ENABLE_D3D11_SUPPORT OFF CACHE BOOL "")
set(NRI_ENABLE_D3D12_SUPPORT ${PKZL_ENABLE_D3D12} CACHE BOOL "" FORCE)
# The Agility SDK is Microsoft's D3D12 runtime and headers distributed as a NuGet package,
# newer than the copies in Windows and the Windows SDK. NRI's D3D12 backend is written
# against its headers and does not compile with the Windows SDK's, so its support stays on
# (NRI downloads the package itself). A program only runs on the Agility runtime if its
# executable exports D3D12SDKVersion and D3D12SDKPath; Pikzel's programs do not, so they
# use the D3D12 runtime that comes with Windows, and NRI only uses features it reports.
# NRI still copies the Agility runtime into bin/AgilitySDK, where it goes unused.
#
# The NVIDIA and AMD driver extension libraries unlock vendor-specific features the engine
# does not use, so they are left out.
set(NRI_ENABLE_AGILITY_SDK_SUPPORT ${PKZL_ENABLE_D3D12} CACHE BOOL "" FORCE)
set(NRI_ENABLE_NVAPI OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_AMDAGS OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_WGPU_SUPPORT OFF CACHE BOOL "")
set(NRI_ENABLE_METAL_SUPPORT OFF CACHE BOOL "")
set(NRI_ENABLE_NONE_SUPPORT OFF CACHE BOOL "")
set(NRI_ENABLE_NVTX_SUPPORT OFF CACHE BOOL "")
set(NRI_ENABLE_IMGUI_EXTENSION OFF CACHE BOOL "")

FetchContent_Declare(
   nri
   GIT_REPOSITORY https://github.com/NVIDIA-RTX/NRI.git
   GIT_TAG v191
   GIT_SHALLOW TRUE
   SYSTEM
)

FetchContent_MakeAvailable(spdlog glfw nri)

# NRI stops waiting for the GPU after 5 seconds, which is not always enough for a software driver,
# such as the one the Linux workflow runs the rendering tests on. A GPU that has really hung is
# reset by the operating system or its driver, which ends the wait whatever this is.
foreach(nriBackend IN ITEMS NRI_VK NRI_D3D12)
   if(TARGET ${nriBackend})
      target_compile_definitions(${nriBackend} PRIVATE NRI_TIMEOUT_FENCE=60000u)
   endif()
endforeach()
pikzel_add_third_party_notice("spdlog" "${spdlog_SOURCE_DIR}/LICENSE")
pikzel_add_third_party_notice("GLFW" "${glfw_SOURCE_DIR}/LICENSE.md")
pikzel_add_third_party_notice("NVIDIA NRI" "${nri_SOURCE_DIR}/LICENSE.txt")
# What NRI fetches for itself, and builds into its backends.
FetchContent_GetProperties(vulkan_headers SOURCE_DIR vulkanHeadersDirectory)
FetchContent_GetProperties(vma SOURCE_DIR vmaDirectory)
pikzel_add_third_party_notice("Vulkan-Headers" "${vulkanHeadersDirectory}/LICENSE.md" "${vulkanHeadersDirectory}/LICENSES/Apache-2.0.txt")
pikzel_add_third_party_notice("Vulkan Memory Allocator" "${vmaDirectory}/LICENSE.txt")
if(PKZL_ENABLE_D3D12)
   FetchContent_GetProperties(d3d12ma SOURCE_DIR d3d12maDirectory)
   pikzel_add_third_party_notice("D3D12 Memory Allocator" "${d3d12maDirectory}/LICENSE.txt")
endif()
# Not a library, but code the engine's shaders have a version of.
pikzel_add_third_party_notice("Khronos PBR Neutral tone mapper" "${CMAKE_CURRENT_LIST_DIR}/Licenses/PbrNeutral.txt" "${vulkanHeadersDirectory}/LICENSES/Apache-2.0.txt")

# RTM (Realtime Math): CPU mathematics.
#
# RTM is header-only. Its own CMake project only builds RTM's tests, so the package is just
# downloaded, and an interface target is defined here that adds its include directory.
FetchContent_Declare(
   rtm
   GIT_REPOSITORY https://github.com/nfrechette/rtm.git
   GIT_TAG v2.4.0
   GIT_SHALLOW TRUE
   GIT_SUBMODULES "" # RTM's submodules are only for its own tests and benchmarks
   SOURCE_SUBDIR "no-cmake-project" # download only; nothing to build
)
FetchContent_MakeAvailable(rtm)
pikzel_add_third_party_notice("RTM (Realtime Math)" "${rtm_SOURCE_DIR}/LICENSE")

add_library(rtm INTERFACE)
add_library(rtm::rtm ALIAS rtm)
target_include_directories(rtm SYSTEM INTERFACE "${rtm_SOURCE_DIR}/includes")

# fastgltf: glTF 2.0 parsing.
#
# glTF is the engine's main interchange format for models and animation. fastgltf parses
# the JSON (with simdjson, which its CMake project downloads itself) and binary GLB
# containers, loads external and embedded buffers, and reads accessor data in any of the
# component types glTF allows. It does not decode images, and it does not convert anything
# into an engine representation: that is the importer's job (see PikzelAssetPipeline/GltfImporter.h).
set(FASTGLTF_ENABLE_INSTALL OFF)

FetchContent_Declare(
   fastgltf
   GIT_REPOSITORY https://github.com/spnda/fastgltf.git
   GIT_TAG v1.0.1
   GIT_SHALLOW TRUE
   SYSTEM
)
FetchContent_MakeAvailable(fastgltf)

# fastgltf builds the libraries it downloads with its own strict warnings, which they do not meet.
if(NOT MSVC)
   foreach(fastgltfLibrary IN ITEMS fastgltf_simdjson fastgltf_simdutf)
      if(TARGET ${fastgltfLibrary})
         target_compile_options(${fastgltfLibrary} PRIVATE -w)
      endif()
   endforeach()
endif()

# ufbx: FBX parsing.
#
# glTF is the engine's main format, but much of the character and animation content artists
# use (Mixamo, most asset stores) ships only as FBX. FBX is a proprietary format with no
# specification, and its scene model differs from glTF's in ways that are tedious to get
# right: pivots and pre/post rotations, geometry transforms that apply to a node's mesh but
# not its children, scale inheritance modes, Euler-angle animation curves with several
# rotation orders, polygons rather than triangles, and a different unit and up axis per
# exporter. ufbx handles all of these, is tested against the files the official FBX SDK
# writes, and turns them into a plain scene of nodes, meshes, skins and animation. The
# importer (PikzelAssetPipeline/FbxImporter.h) then converts that into ModelData, as GltfImporter does
# for glTF.
#
# OpenFBX, the other common open-source choice, was considered: it is smaller, but leaves
# pivots, unit and axis conversion, animation evaluation and material conversion to the
# caller, which is exactly the FBX-specific work that is not worth reimplementing here.
#
# ufbx is a single C file and header, in the public domain (or MIT). The release archive
# includes test data the build does not use; only ufbx.c is compiled, as a small static
# library of its own because it is C, like MikkTSpace.
FetchContent_Declare(
   ufbx
   URL "https://github.com/ufbx/ufbx/archive/refs/tags/v0.23.1.zip"
   URL_HASH SHA256=3e5d8219f5b634fd374949808206eba1a1da49b2b2e3ee31ff0bd228c0abd469
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SOURCE_SUBDIR "no-cmake-project" # download and extract only; built below
)
FetchContent_MakeAvailable(ufbx)

add_library(ufbx STATIC "${ufbx_SOURCE_DIR}/ufbx.c")
add_library(ufbx::ufbx ALIAS ufbx)
target_include_directories(ufbx SYSTEM PUBLIC "${ufbx_SOURCE_DIR}")

# miniaudio: audio output and decoding.
#
# miniaudio is a single C library, in the public domain (or MIT-0), with output backends for
# every desktop platform (WASAPI, CoreAudio, ALSA, PulseAudio, and a null backend), decoders
# for WAV, FLAC and MP3, and sample rate converters and filters that work on their own. FMOD and
# Wwise are proprietary complete audio engines that would replace the subsystem rather than
# support it; OpenAL Soft is LGPL with a dated API; SoLoud is barely maintained (see
# docs/Audio.md).
#
# Only its low level is used: the device, which calls back for samples, and the decoders. The
# mixer is the engine's own. So its high-level engine, node graph and resource manager are
# compiled out (MA_NO_ENGINE, MA_NO_NODE_GRAPH, MA_NO_RESOURCE_MANAGER), which also makes that
# choice visible here. The definitions are PUBLIC so that every file including miniaudio.h agrees
# with how the library was built.
#
# The release archive carries test data and tools the build does not use; only miniaudio.c is
# compiled, as a small static library of its own because it is C, like ufbx.
FetchContent_Declare(
   miniaudio
   URL "https://github.com/mackron/miniaudio/archive/refs/tags/0.11.25.zip"
   URL_HASH SHA256=580b1635c99621971c8053cd487fbc905d1c24d4395bb09214ff77026e5608e1
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SOURCE_SUBDIR "no-cmake-project" # download and extract only; built below
)
FetchContent_MakeAvailable(miniaudio)
pikzel_add_third_party_notice("miniaudio" "${miniaudio_SOURCE_DIR}/LICENSE")

add_library(miniaudio STATIC "${miniaudio_SOURCE_DIR}/miniaudio.c")
add_library(miniaudio::miniaudio ALIAS miniaudio)
target_include_directories(miniaudio SYSTEM PUBLIC "${miniaudio_SOURCE_DIR}")
target_compile_definitions(miniaudio PUBLIC MA_NO_ENGINE MA_NO_NODE_GRAPH MA_NO_RESOURCE_MANAGER)

# stb_image: PNG, JPEG and TGA decoding.
#
# glTF textures are PNG or JPEG files, which fastgltf hands over undecoded, and FBX files
# commonly add TGA. stb_image is a single public-domain header that decodes all three,
# which is all the importers need. It is
# not a hardened decoder, so it should only be given trusted files, which is the case for
# assets an engine imports from its own projects. The same source has stb_dxt, which compresses
# normal maps (see PikzelAssetPipeline/TextureCompression.cpp).
#
# stb has no release tags, so it is pinned to a commit, downloaded as an archive and
# checked against a hash. It is header-only with no CMake project of its own, so an
# interface target is defined here, as for RTM. The implementation is compiled once, in
# PikzelAssetPipeline/ImageFile.cpp.
FetchContent_Declare(
   stb
   URL "https://github.com/nothings/stb/archive/4e9b368bfc071e97206ea5c6adba68dd0cbf8897.zip"
   URL_HASH SHA256=39762cf446c1fa144e810546bf89406c1262e9d2116b5898e1b87cccc7c24a30
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SOURCE_SUBDIR "no-cmake-project" # download and extract only; there is nothing to build
)
FetchContent_MakeAvailable(stb)
pikzel_add_third_party_notice("stb" "${stb_SOURCE_DIR}/LICENSE")

add_library(stb INTERFACE)
add_library(stb::stb ALIAS stb)
target_include_directories(stb SYSTEM INTERFACE "${stb_SOURCE_DIR}")

# dds-ktx: DDS file parsing.
#
# DDS is the DirectX texture container, and many assets (Amazon Lumberyard's Bistro, for
# one) ship their textures as DDS files holding block-compressed (BC) data with prebuilt mip
# levels. A DDS file is a header followed by the texel data, so the hard part of reading one
# is not the data but the header: decades of writers describe the same formats in different
# ways (FourCC codes, channel bit masks, or the newer DX10 extension header). dds-ktx maps
# all of these to one format enumeration and finds each mip level's data. It does not decode
# anything, which suits the engine: block-compressed data is handed to the GPU as it is (see
# Asset/Image.h). dds-ktx is a single C header,
# BSD-2 licensed.
#
# The last release tag (v1.1) predates fixes for malformed files, so it is pinned to a
# commit and checked against a hash, like stb. The implementation is compiled once, in
# PikzelAssetPipeline/ImageFile.cpp.
FetchContent_Declare(
   ddsktx
   URL "https://github.com/septag/dds-ktx/archive/5560d77b4432843b42282867c3c464e18f685bf3.zip"
   URL_HASH SHA256=6fe15e9c5157f76ecf124f08c70d71e9a69f47575603fc35e3882880b31f16ba
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SOURCE_SUBDIR "no-cmake-project" # download and extract only; there is nothing to build
)
FetchContent_MakeAvailable(ddsktx)

add_library(ddsktx INTERFACE)
add_library(ddsktx::ddsktx ALIAS ddsktx)
target_include_directories(ddsktx SYSTEM INTERFACE "${ddsktx_SOURCE_DIR}")

# MikkTSpace: tangent generation for normal mapping.
#
# A normal map stores normals relative to a tangent frame at each vertex, and only decodes
# correctly with the same frame the baking tool used. MikkTSpace is the algorithm nearly all
# bakers (Blender, Substance, xNormal, Marmoset) use, and glTF requires it when a file has
# no tangents of its own. Reimplementing it would have to match its every detail to give
# the same frames, so the reference implementation is used: one C file, zlib licence.
#
# It has no release tags, so it is pinned to a commit and checked against a hash, like stb.
# It is built as a small static library of its own because it is C, not C++.
FetchContent_Declare(
   mikktspace
   URL "https://github.com/mmikk/MikkTSpace/archive/3e895b49d05ea07e4c2133156cfa94369e19e409.zip"
   URL_HASH SHA256=0fd3d51f10dd521cfb72195c6fc8112fe935a48f7ed86c511f3b2b9ffebea45d
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SOURCE_SUBDIR "no-cmake-project" # download and extract only; built below
)
FetchContent_MakeAvailable(mikktspace)
pikzel_add_third_party_notice("MikkTSpace" "${CMAKE_CURRENT_LIST_DIR}/Licenses/MikkTSpace.txt")

add_library(mikktspace STATIC "${mikktspace_SOURCE_DIR}/mikktspace.c")
add_library(mikktspace::mikktspace ALIAS mikktspace)
target_include_directories(mikktspace SYSTEM PUBLIC "${mikktspace_SOURCE_DIR}")

# meshoptimizer: reordering meshes for the GPU.
#
# A GPU draws the same triangles faster in an order that reuses the vertices it has just
# transformed, hides later triangles behind earlier ones, and reads vertices in sequence (see
# PikzelAssetPipeline/MeshOptimization.h). meshoptimizer is the established library for this, MIT licensed,
# with no dependencies, and a C interface that works on plain index and vertex arrays. It also
# simplifies meshes, splits them into meshlets and compresses them, which the engine does not
# use yet.
set(MESHOPT_INSTALL OFF)

FetchContent_Declare(
   meshoptimizer
   URL "https://github.com/zeux/meshoptimizer/archive/refs/tags/v1.3.zip"
   URL_HASH SHA256=5dd9e840781cd4b30105a7fc03617418dad3638daf5b1a878511ec5d57631ea8
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SYSTEM
)
FetchContent_MakeAvailable(meshoptimizer)
add_library(meshoptimizer::meshoptimizer ALIAS meshoptimizer)

# bc7enc: BC7 texture compression.
#
# BC7 is the block format for color textures (see Asset/Image.h), and its encoder is the one
# hard part of it: each 4x4 block can be stored in 8 modes, most with several ways of splitting
# it into regions, and the encoder searches them for the closest. bc7enc is a small encoder
# (one source file, MIT licensed or public domain) by Rich Geldreich. Normal maps, in BC5, use
# stb_dxt, which comes with stb.
#
# KTX-Software was the original plan. It does not encode BC7 itself: it encodes to UASTC, a
# format made to convert to any GPU's own, and converts that. The engine only runs on GPUs with
# BC7, and the detour costs time and quality: on the textures measured it was
# slower and further from the original (see docs/AssetSystem.md), and it is a 214 MB download.
#
# It has no release tags, so it is pinned to a commit and checked against a hash, like stb. It is
# built by a CMake project of its own, which has it optimised even in debug builds.
FetchContent_Declare(
   bc7enc
   URL "https://github.com/richgel999/bc7enc_rdo/archive/b9438627eef73a1157e84201b6fa6eb2ffd6d9f0.zip"
   URL_HASH SHA256=e4b9328266568c8c345186bc246328b2dc6a248660b8c56d22e0771f00f83090
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SOURCE_SUBDIR "no-cmake-project" # download and extract only; built below
)
FetchContent_MakeAvailable(bc7enc)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/bc7enc" "${CMAKE_BINARY_DIR}/bc7enc")

# EnTT: entity component system storage.
#
# EnTT stores each component type in its own sparse set (see docs/EcsStorage.md for why
# this was chosen over an archetype ECS). It is header-only; its CMake project defines the
# EnTT::EnTT interface target and builds nothing unless its own tests are requested.
# SYSTEM matters here: at C++23 EnTT's headers trigger deprecation warnings (its
# user-defined literals use the older `operator"" _hs` spelling), and marking the include
# directory as a system one silences those without hiding warnings in engine code.
FetchContent_Declare(
   entt
   GIT_REPOSITORY https://github.com/skypjack/entt.git
   GIT_TAG v4.0.0
   GIT_SHALLOW TRUE
   SYSTEM
)
FetchContent_MakeAvailable(entt)
pikzel_add_third_party_notice("EnTT" "${entt_SOURCE_DIR}/LICENSE")

# Box3D: rigid body physics.
#
# Box3D is Erin Catto's 3D successor to Box2D, written in C and MIT licensed. It was chosen over
# Jolt, the other strong candidate, for three reasons: its solver is the same wide, SIMD,
# soft-step design as Box2D v3, which Catto documents in talks and blog posts, so the
# algorithms behind it can be studied; its code is small and readable, which suits a codebase
# meant to be learned from; and its geometric "mover" (a capsule moved by collision planes
# rather than forces) is the kind of character controller a game wants. Jolt is more mature
# and has ragdoll tooling Box3D lacks so far.
#
# Box3D is young (0.1), and its API still changes, so it is pinned to an exact commit and
# upgraded deliberately. Its C API is used only inside src/Pikzel/Physics (see
# Physics/PhysicsWorld.h), so an upgrade that breaks it touches one subsystem.
#
# Box3D's CMake project hides its samples, tests and benchmarks from a project that fetches it,
# and builds a static library. Its optional double precision positions (for very large worlds)
# are left off. It has no release after 0.1, so it is pinned to a commit and checked against a
# hash, like stb.
FetchContent_Declare(
   box3d
   URL "https://github.com/erincatto/box3d/archive/be8c7318901dbb14b9fbb26fe0a7a48850f53b0e.zip"
   URL_HASH SHA256=15012a73a7e6fe3c59d1496d0270a5dc9a47ff962a8ad0044a7c7ada01a576b1
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SYSTEM
)
FetchContent_MakeAvailable(box3d)
pikzel_add_third_party_notice("Box3D" "${box3d_SOURCE_DIR}/LICENSE" "${CMAKE_CURRENT_LIST_DIR}/Licenses/Box3DBundled.txt")

# nlohmann/json: JSON reading and writing, for scene files.
#
# Scenes are saved as JSON so that they are readable, can be edited by hand in a pinch, and
# show meaningful diffs under version control. nlohmann/json is the most widely used C++
# JSON library, and its value-based interface reads naturally. It is slower to compile and
# to parse than alternatives such as simdjson (which fastgltf uses internally, but which only
# reads), so it is kept out of engine headers: only the serializer's .cpp includes it.
#
# The release's json.tar.xz holds just the headers and CMake project (about 110 KB), rather
# than the whole repository with its test data, so it is downloaded as an archive and checked
# against a hash, like stb. Its CMake project defines the nlohmann_json::nlohmann_json
# interface target.
set(JSON_Install OFF)

FetchContent_Declare(
   json
   URL "https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz"
   URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SYSTEM
)
FetchContent_MakeAvailable(json)
pikzel_add_third_party_notice("nlohmann/json" "${json_SOURCE_DIR}/LICENSE.MIT" "${CMAKE_CURRENT_LIST_DIR}/Licenses/NlohmannJsonBundled.txt")

# Dear ImGui: the user interface of the editor and of examples built on PikzelImGui. Only
# needed when the editor or the examples are built.
#
# The docking branch is used: its dockable, tear-off windows are what an editor's layout is
# built from, and it is otherwise the same as the main branch (they are released together).
# ImGui has no CMake project of its own; its sources are meant to be compiled into the
# program that uses them, so a static library target is defined here.
#
# Of ImGui's backends, only the GLFW platform backend (input, cursors, clipboard) is used.
# imgui_stdlib adds InputText overloads that edit a std::string.
# Rendering goes through the editor's own renderer backend, built on the engine's renderer
# rather than on a graphics API (see src/PikzelImGui/ImGuiRenderer.h).
#
# IMGUI_DISABLE_OBSOLETE_FUNCTIONS keeps the editor off APIs ImGui is phasing out.
if(PKZL_BUILD_EDITOR OR PKZL_BUILD_EXAMPLES)
   FetchContent_Declare(
      imgui
      GIT_REPOSITORY https://github.com/ocornut/imgui.git
      GIT_TAG v1.93.0-docking
      GIT_SHALLOW TRUE
      SOURCE_SUBDIR "no-cmake-project" # download only; built below
   )
   FetchContent_MakeAvailable(imgui)

   add_library(
      imgui STATIC
      "${imgui_SOURCE_DIR}/imgui.cpp"
      "${imgui_SOURCE_DIR}/imgui_demo.cpp"
      "${imgui_SOURCE_DIR}/imgui_draw.cpp"
      "${imgui_SOURCE_DIR}/imgui_tables.cpp"
      "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
      "${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp"
      "${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp"
   )
   add_library(imgui::imgui ALIAS imgui)
   target_include_directories(imgui SYSTEM PUBLIC "${imgui_SOURCE_DIR}" "${imgui_SOURCE_DIR}/backends" "${imgui_SOURCE_DIR}/misc/cpp")
   target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
   # Stops GLFW's header including OpenGL's, which a Linux machine may not have and nothing uses.
   target_compile_definitions(imgui PRIVATE GLFW_INCLUDE_NONE)
   target_link_libraries(imgui PRIVATE glfw)

   # imgui-node-editor (thedmd): presentation of node graphs, for PikzelImGui's graph editor.
   #
   # Nodes, pins and links, panning and zooming, selection, and dragging out new links are a
   # large amount of fiddly interaction code, and this library provides them with an
   # immediate-mode interface in ImGui's style. It draws and interacts only: what a node or link
   # is stays with the engine's graph model (see src/PikzelImGui/GraphEditor.h), which is the
   # only code that uses it.
   #
   # Its last release (0.9.3) predates the ImGui versions the engine uses; the develop branch
   # keeps it compiling against current ImGui, so it is pinned to a commit and checked against a
   # hash, like stb. Only the library's sources are built, not its examples. It brings its own
   # small JSON parser (crude_json) for its optional settings file, which the graph editor does
   # not use: node positions are saved with the graph instead.
   FetchContent_Declare(
      imgui_node_editor
      URL "https://github.com/thedmd/imgui-node-editor/archive/27bcacec350a37db43e3afb8d37223237912577c.zip"
      URL_HASH SHA256=bab9d364fbdea704a37a3d1131903497f37ca312efe797ce4403728f356fe60b
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      SOURCE_SUBDIR "no-cmake-project" # download and extract only; built below
   )
   FetchContent_MakeAvailable(imgui_node_editor)

   add_library(
      imgui_node_editor STATIC
      "${imgui_node_editor_SOURCE_DIR}/crude_json.cpp"
      "${imgui_node_editor_SOURCE_DIR}/imgui_canvas.cpp"
      "${imgui_node_editor_SOURCE_DIR}/imgui_node_editor.cpp"
      "${imgui_node_editor_SOURCE_DIR}/imgui_node_editor_api.cpp"
   )
   add_library(imgui_node_editor::imgui_node_editor ALIAS imgui_node_editor)
   target_include_directories(imgui_node_editor SYSTEM PUBLIC "${imgui_node_editor_SOURCE_DIR}")
   target_link_libraries(imgui_node_editor PUBLIC imgui)
endif()

# The editor's other user interface libraries. Only needed when the editor is built.
if(PKZL_BUILD_EDITOR)
   # nativefiledialog-extended (NFDe): the operating system's open and save dialogs, for the
   # editor's File menu.
   #
   # Each platform's dialog has its own API (IFileDialog through COM on Windows, NSSavePanel on
   # macOS, GTK or the XDG desktop portal on Linux). NFDe wraps them behind one small C
   # interface, and accepts a parent window so the dialog is modal to the editor. It is a
   # maintained fork of the original nativefiledialog, under the zlib licence.
   #
   # On Linux it uses the XDG desktop portal (over D-Bus) rather than GTK. GTK would link a
   # whole second UI toolkit into the editor, and its main loop can conflict with GLFW's; the
   # portal asks the desktop environment to show its own dialog, which also matches the
   # desktop the user has chosen. Building needs the D-Bus development package (libdbus-1-dev),
   # and the Wayland ones (libwayland-dev and wayland-protocols).
   set(NFD_BUILD_TESTS OFF)
   set(NFD_INSTALL OFF)
   # A cache variable, unlike the others: NFDe declares this option inside a directory whose CMake
   # version requirement is old enough for option() to discard a normal variable (policy CMP0077).
   set(NFD_PORTAL ON CACHE BOOL "Use the XDG desktop portal for file dialogs on Linux" FORCE)

   FetchContent_Declare(
      nfd
      URL "https://github.com/btzy/nativefiledialog-extended/archive/refs/tags/v1.4.1.zip"
      URL_HASH SHA256=ffd177323a36c313de0ef0187f956aa65f32f12639f86fb204b5c8558e0a22f6
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      SYSTEM
   )
   FetchContent_MakeAvailable(nfd)

   # On Linux, NFDe generates code from a Wayland protocol file that its repository holds in a
   # submodule, which GitHub's archives leave out. The system's wayland-protocols package has it.
   if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
      find_package(PkgConfig REQUIRED)
      pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols)
      pkg_get_variable(waylandProtocolsDirectory wayland-protocols pkgdatadir)
      file(COPY "${waylandProtocolsDirectory}/unstable/xdg-foreign" DESTINATION "${nfd_SOURCE_DIR}/3ps/wayland-protocols/unstable")
   endif()

   # ImGuizmo: the viewport's transform gizmo (arrows, rings and boxes for moving, turning and
   # scaling the selected entity).
   #
   # A gizmo looks simple but is fiddly to get right: picking the handle under the mouse in
   # 3D, projecting a drag onto an axis or plane that may be nearly edge-on to the camera, and
   # drawing so it stays a constant size on screen. ImGuizmo does this in one source file, with
   # an immediate-mode interface that fits the rest of the editor.
   #
   # It has no release since 1.10, and later commits keep it compiling against current ImGui,
   # so it is pinned to a commit and checked against a hash, like stb. Only ImGuizmo.cpp is
   # built: the repository's other widgets (sequencer, curve editor, ...) are not used.
   FetchContent_Declare(
      imguizmo
      URL "https://github.com/CedricGuillemet/ImGuizmo/archive/105e4fde45e4e74aae8973d98750820ef7aca7e2.zip"
      URL_HASH SHA256=754fca4e8c66c5a255f953239b5181385228923f646d1a39bdca5ba18acc7cfd
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      SOURCE_SUBDIR "no-cmake-project" # download and extract only; built below
   )
   FetchContent_MakeAvailable(imguizmo)

   add_library(imguizmo STATIC "${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp")
   add_library(imguizmo::imguizmo ALIAS imguizmo)
   target_include_directories(imguizmo SYSTEM PUBLIC "${imguizmo_SOURCE_DIR}/src")
   target_link_libraries(imguizmo PUBLIC imgui)
endif()

# Catch2: unit testing. Only needed when the tests are built.
if(PKZL_BUILD_TESTS)
   FetchContent_Declare(
      Catch2
      GIT_REPOSITORY https://github.com/catchorg/Catch2.git
      GIT_TAG v3.9.1
      GIT_SHALLOW TRUE
      SYSTEM
   )
   FetchContent_MakeAvailable(Catch2)
   list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
endif()

# Tracy: frame profiler. Only fetched when PKZL_ENABLE_PROFILING is on (see the top-level
# CMakeLists.txt and docs/Profiling.md).
#
# Tracy is a client library compiled into the program, which records timed zones, frame marks,
# plots and messages, and streams them over a socket to the Tracy profiler GUI, a separate
# program. It was chosen because it is the established open-source frame profiler for games:
# nanosecond-resolution CPU zones cheap enough to leave in shipping-quality code, GPU zones,
# lock and memory tracking, and a viewer good enough that there is no reason to write one.
#
# The client and the GUI talk over a network protocol that changes between releases, so the GUI
# must be the same version as the tag below.
#
# Options, set as cache entries so that a build directory can override them:
#  - TRACY_ENABLE: compiles the client in. Without it Tracy's macros are empty; Pikzel's own
#    macros (Core/Profiler.h) go further and do not include Tracy at all.
#  - TRACY_ON_DEMAND: records nothing until a profiler connects. Without it, the client buffers
#    everything from the moment the program starts, which grows without limit if nothing ever
#    connects. With it, an instrumented build that is not being profiled pays only for a flag
#    check per zone.
#  - TRACY_ONLY_LOCALHOST: the client listens on the loopback interface only. By default it
#    accepts connections from anywhere on the network and announces itself there, which a
#    development build has no need for. Turn it off to profile a program on another machine.
#  - TRACY_NO_CRASH_HANDLER: Tracy's crash handler catches access violations, to send the last
#    of the profile before the program dies. The .NET runtime that runs C# scripts raises
#    access violations on purpose, to turn null dereferences into NullReferenceExceptions, and
#    Tracy would take those for crashes and end the program.
if(PKZL_ENABLE_PROFILING)
   set(TRACY_ENABLE ON CACHE BOOL "")
   set(TRACY_ON_DEMAND ON CACHE BOOL "")
   set(TRACY_ONLY_LOCALHOST ON CACHE BOOL "")
   set(TRACY_NO_CRASH_HANDLER ON CACHE BOOL "")

   FetchContent_Declare(
      tracy
      GIT_REPOSITORY https://github.com/wolfpld/tracy.git
      GIT_TAG v0.15.0
      GIT_SHALLOW TRUE
      SYSTEM
   )
   FetchContent_MakeAvailable(tracy)
   pikzel_add_third_party_notice("Tracy" "${tracy_SOURCE_DIR}/LICENSE")

   # Tracy's tools are built from the same source, so that their versions always match the
   # client's, and copied into the runtime output directory beside the programs they profile:
   #  - tracy-profiler: the profiler GUI, which connects to an instrumented program.
   #  - tracy-capture: records a trace from the command line, with no GUI, into a .tracy file that
   #    the profiler opens later; for example from PikzelRun on a build machine.
   #  - tracy-csvexport: prints a trace's zone statistics as CSV, for scripts and comparisons.
   #
   # Each is built as an external project, which configures and builds it as a separate CMake
   # project at build time, rather than with add_subdirectory. They are applications with their
   # own settings (C++20, link-time optimisation, AVX2) and their own copies of libraries (GLFW,
   # Dear ImGui, zstd, capstone and others), fetched by their own builds; in this build tree they
   # would clash with the engine's targets and options. They are always built optimised, whatever
   # the engine's build type, and only once: they are not rebuilt unless their build directories
   # are deleted. Their downloads share one cache, so each library is fetched once.
   #
   # The profiler's build also downloads pandoc (to embed its user manual) into the user's cache
   # directory. On Linux it needs the Wayland, EGL, xkbcommon and wayland-protocols development
   # packages (or configure with PKZL_BUILD_TRACY_PROFILER=OFF and install the tools some other
   # way).
   if(PKZL_BUILD_TRACY_PROFILER)
      include(ExternalProject)

      # Builds Tracy's tool `name` (a target of the project in the Tracy source's `subdirectory`)
      # and copies its executable into the runtime output directory.
      function(pikzel_add_tracy_tool name subdirectory)
         ExternalProject_Add(
            ${name}
            SOURCE_DIR "${tracy_SOURCE_DIR}/${subdirectory}"
            BINARY_DIR "${CMAKE_BINARY_DIR}/tracy-tools/${name}"
            PREFIX "${CMAKE_BINARY_DIR}/tracy-tools/${name}-prefix"
            CMAKE_ARGS
               -DCMAKE_BUILD_TYPE=Release
               -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
               -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
               -DCPM_SOURCE_CACHE=${CMAKE_BINARY_DIR}/tracy-tools/cpm-cache
               # As for the engine (see the top-level CMakeLists.txt): the tools do not use C++20
               # modules, and with scanning on, some CMake versions fail to build their C libraries.
               -DCMAKE_CXX_SCAN_FOR_MODULES=OFF
            BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target ${name}
            INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_if_different "<BINARY_DIR>/${name}${CMAKE_EXECUTABLE_SUFFIX}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
            # In Ninja's console pool, so they build one at a time, showing their progress, rather
            # than three large builds competing with each other and the engine's for the CPU.
            USES_TERMINAL_CONFIGURE TRUE
            USES_TERMINAL_BUILD TRUE
         )
         set_target_properties(${name} PROPERTIES FOLDER "ThirdParty")
      endfunction()

      pikzel_add_tracy_tool(tracy-profiler profiler)
      pikzel_add_tracy_tool(tracy-capture capture)
      pikzel_add_tracy_tool(tracy-csvexport csvexport)
   endif()
endif()

# Slang: shader compiler.
#
# Shaders are compiled at build time by the slangc command-line compiler (see Shaders.cmake),
# so the engine does not need to link the Slang library yet. Building Slang from source
# takes a long time, so the official prebuilt release is downloaded instead. When the
# engine starts using Slang's reflection API, the same package also provides the library.
set(PKZL_SLANG_VERSION 2026.20)

if(CMAKE_HOST_WIN32)
   set(PKZL_SLANG_PACKAGE "slang-${PKZL_SLANG_VERSION}-windows-x86_64.zip")
   set(PKZL_SLANG_HASH e6dd32bbddf1720ebb4e679d55e9635ce792865a5bd84f3d2cd9af28647c0174)
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
   set(PKZL_SLANG_PACKAGE "slang-${PKZL_SLANG_VERSION}-linux-x86_64.tar.gz")
   set(PKZL_SLANG_HASH e863e568c204810d6e8bc31852f056aef6763c55ea9925db2db7affa060347c9)
else()
   message(FATAL_ERROR "No prebuilt Slang package is configured for ${CMAKE_HOST_SYSTEM_NAME}")
endif()

FetchContent_Declare(
   slang
   URL "https://github.com/shader-slang/slang/releases/download/v${PKZL_SLANG_VERSION}/${PKZL_SLANG_PACKAGE}"
   URL_HASH SHA256=${PKZL_SLANG_HASH}
   DOWNLOAD_EXTRACT_TIMESTAMP TRUE
   SOURCE_SUBDIR "no-cmake-project" # download and extract only; there is nothing to build
)
FetchContent_MakeAvailable(slang)

find_program(
   PKZL_SLANGC_EXECUTABLE
   NAMES slangc
   PATHS "${slang_SOURCE_DIR}/bin"
   NO_DEFAULT_PATH
   REQUIRED
)

# DirectX Shader Compiler (DXC): DXIL code generation for D3D12.
#
# Slang does not generate DXIL itself. It translates Slang to HLSL and hands that to DXC's
# dxcompiler.dll, which the Slang package does not include. The official prebuilt DXC
# release is downloaded and its location given to slangc (see Shaders.cmake). The package
# also contains dxil.dll, which signs the DXIL: D3D12 refuses unsigned shaders unless
# experimental features are enabled, and dxcompiler.dll loads dxil.dll from its own
# directory to do the signing.
#
# The Windows SDK also includes a copy of DXC, but its version depends on which SDK is
# installed. A pinned download keeps shader output the same on every machine.
if(PKZL_ENABLE_D3D12)
   FetchContent_Declare(
      dxc
      URL "https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.9.2609/dxc_2026_09_29.zip"
      URL_HASH SHA256=ad31b1fc8443175d204f77a611fdb3ef2ec42759bdc2f1167368de24a4a7e7f1
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      SOURCE_SUBDIR "no-cmake-project" # download and extract only; there is nothing to build
   )
   FetchContent_MakeAvailable(dxc)

   set(PKZL_DXC_DIRECTORY "${dxc_SOURCE_DIR}/bin/x64")
   if(NOT EXISTS "${PKZL_DXC_DIRECTORY}/dxcompiler.dll" OR NOT EXISTS "${PKZL_DXC_DIRECTORY}/dxil.dll")
      message(FATAL_ERROR "dxcompiler.dll and dxil.dll were not found in ${PKZL_DXC_DIRECTORY}")
   endif()
endif()

# Keep third-party targets out of the way in IDE solution views.
foreach(thirdPartyTarget IN ITEMS spdlog glfw update_mappings NRI NRI_Shared NRI_VK NRI_D3D12 fastgltf fastgltf_simdjson ufbx miniaudio mikktspace meshoptimizer bc7enc bc7decomp imgui imgui_node_editor imguizmo nfd Catch2 Catch2WithMain TracyClient)
   if(TARGET ${thirdPartyTarget})
      set_target_properties(${thirdPartyTarget} PROPERTIES FOLDER "ThirdParty")
   endif()
endforeach()
