# Build-time shader compilation.
#
# Shaders are written in Slang and compiled by slangc as part of the normal build, rather
# than at run time. Errors in shader code then show up as build errors, and programs start
# without paying for shader compilation. The trade-off is that shaders cannot yet be edited
# while a program is running; run-time compilation (for hot reload) can be added alongside
# this later, using the Slang library rather than the command-line compiler.
#
# Each entry point is compiled into a file of its own, named <source>.<entry point>.<ext>:
# .spv (SPIR-V) for Vulkan, and, when PKZL_ENABLE_D3D12 is on, also .dxil for D3D12. One
# file per entry point is forced by D3D12. A DXIL file holding several entry points is a
# library, which only ray tracing and work graph pipelines can use; a graphics pipeline
# needs one compiled shader per stage. SPIR-V has no such limit, but using the same layout
# for both keeps the engine's shader loading the same for every graphics API.

# Vulkan binding offsets.
#
# HLSL-style shaders bind resources to registers of four kinds: b (constant buffers),
# t (shader resources), u (read-write resources) and s (samplers). D3D12 keeps each kind in
# its own namespace, so b0, t0 and s0 can all exist at once. Vulkan has a single binding
# namespace per descriptor set, so the kinds are shifted into separate ranges: t0 becomes
# binding 128, b0 becomes binding 32, and so on. D3D12 needs no shifting, so these only
# apply to SPIR-V.
#
# The shader compiler (when it assigns binding numbers) and NRI (when it builds the matching
# Vulkan descriptor set layouts) must use the same offsets. They are defined once here,
# passed to slangc below, and passed to the engine as compile definitions (see
# src/Pikzel/CMakeLists.txt).
set(PKZL_VK_BINDING_OFFSET_SAMPLER 0)
set(PKZL_VK_BINDING_OFFSET_CONSTANT_BUFFER 32)
set(PKZL_VK_BINDING_OFFSET_READ_WRITE 64)
set(PKZL_VK_BINDING_OFFSET_SHADER_RESOURCE 128)

# D3D12 shader model. 6.6 is widely supported by current GPU drivers, and is the first to
# allow direct bindless resource access (ResourceDescriptorHeap), which the renderer is
# likely to want. Lower it if older hardware must be supported.
set(PKZL_D3D12_SHADER_MODEL sm_6_6)

# spirv-opt, from SPIRV-Tools, strips the names slangc leaves in SPIR-V outside Debug builds
# (see "Debug information" below). It comes with the Vulkan SDK, which building the engine does
# not otherwise need, so it is optional: without it, shaders keep their names, with a warning.
# The names are not used at run time (shaders are loaded by file and entry point), so stripping
# changes nothing but what the files give away.
find_program(PKZL_SPIRV_OPT_EXECUTABLE spirv-opt HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
if(NOT PKZL_SPIRV_OPT_EXECUTABLE AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
   message(WARNING "spirv-opt was not found (it comes with the Vulkan SDK), so the SPIR-V shaders of non-Debug builds keep their variable, function and type names. Set PKZL_SPIRV_OPT_EXECUTABLE, or install the Vulkan SDK, to strip them.")
endif()

# Adds a custom command that compiles one entry point of a Slang source file for one
# target (spirv or dxil). Appends the output file to the variable named by outputsVariable.
function(_pikzel_compile_shader_entry_point sourcePath entryPoint target outputPath outputsVariable includeDirectories)
   cmake_path(GET outputPath FILENAME outputName)
   set(depfile "${CMAKE_CURRENT_BINARY_DIR}/Shaders/${outputName}.d")

   if(target STREQUAL "spirv")
      set(
         targetArguments
         -target spirv
         -fvk-use-entrypoint-name
         -fvk-s-shift ${PKZL_VK_BINDING_OFFSET_SAMPLER} all
         -fvk-b-shift ${PKZL_VK_BINDING_OFFSET_CONSTANT_BUFFER} all
         -fvk-u-shift ${PKZL_VK_BINDING_OFFSET_READ_WRITE} all
         -fvk-t-shift ${PKZL_VK_BINDING_OFFSET_SHADER_RESOURCE} all
      )
   elseif(target STREQUAL "dxil")
      set(
         targetArguments
         -target dxil
         -profile ${PKZL_D3D12_SHADER_MODEL}
         -dxc-path "${PKZL_DXC_DIRECTORY}"
      )
   else()
      message(FATAL_ERROR "Unknown shader target: ${target}")
   endif()

   set(includeArguments "")
   foreach(includeDirectory IN LISTS includeDirectories)
      list(APPEND includeArguments -I "${includeDirectory}")
   endforeach()

   cmake_path(GET outputPath PARENT_PATH outputDirectory)

   # Outside Debug builds, SPIR-V is compiled into the build tree first, and spirv-opt strips it
   # into the output (see "Debug information" below). Writing to a file of its own, rather than
   # stripping the output in place, means a failed strip leaves no output, so the next build tries
   # again instead of taking an unstripped file as up to date. Debug builds copy it as it is.
   set(compiledPath "${outputPath}")
   set(finishCommand "")
   if(target STREQUAL "spirv" AND PKZL_SPIRV_OPT_EXECUTABLE)
      set(compiledPath "${CMAKE_CURRENT_BINARY_DIR}/Shaders/${outputName}")
      set(copyArguments "${CMAKE_COMMAND}" -E copy "${compiledPath}" "${outputPath}")
      set(stripArguments "${PKZL_SPIRV_OPT_EXECUTABLE}" --strip-debug --strip-nonsemantic "${compiledPath}" -o "${outputPath}")
      # One argument holding the whole choice, its lists' separators escaped so that it is not
      # split before the generator expression is evaluated; COMMAND_EXPAND_LISTS splits the
      # chosen command afterwards.
      list(JOIN copyArguments "$<SEMICOLON>" copyCommand)
      list(JOIN stripArguments "$<SEMICOLON>" stripCommand)
      set(finishCommand COMMAND "$<IF:$<CONFIG:Debug>,${copyCommand},${stripCommand}>")
   endif()

   # No -stage is given: slangc takes each entry point's stage from its [shader("...")]
   # attribute in the source.
   #
   # Matrices in buffers are read row by row (-matrix-layout-row-major), matching how RTM
   # stores matrices on the CPU. See src/Pikzel/Renderer/ShaderTypes.h.
   #
   # Debug builds keep debug information (-g), so that RenderDoc can step through a shader's
   # Slang source. Slang's debug information embeds that source, comments and all, in every
   # entry point's file, with the compiler's command line: Model.FragmentMain.spv is 609 KB with
   # it, a quarter of that the text of Model.slang and Pbr.slang. Other builds, which are the ones
   # games are packaged from (the release preset is RelWithDebInfo), leave it out and optimise
   # (-O2) instead, so a packaged game ships neither the source nor the size. The cost is that a
   # profile build's shaders show in RenderDoc or Nsight as SPIR-V, without their source.
   #
   # Debug information
   # -----------------
   # Without -g, slangc still names things in SPIR-V: every variable, function, struct and
   # member (OpName, OpMemberName), such as MaterialConstants_std140 and
   # specularRoughnessAnisotropy. Outside Debug builds spirv-opt strips those
   # (--strip-debug), and any non-semantic instructions left (--strip-nonsemantic), when it is
   # available (see PKZL_SPIRV_OPT_EXECUTABLE above). That is a few percent of the size; the point
   # is that a shipped shader is only what the GPU needs. DXIL is not stripped yet.
   # The compiled file is an output too when it is not the output itself, because the depfile
   # slangc writes names it, and Ninja wants a depfile to name one of the command's outputs.
   set(commandOutputs "${outputPath}")
   if(NOT compiledPath STREQUAL outputPath)
      list(APPEND commandOutputs "${compiledPath}")
   endif()
   add_custom_command(
      OUTPUT ${commandOutputs}
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${outputDirectory}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/Shaders"
      COMMAND
         "${PKZL_SLANGC_EXECUTABLE}" "${sourcePath}"
         -entry ${entryPoint}
         ${targetArguments}
         ${includeArguments}
         -matrix-layout-row-major
         $<IF:$<CONFIG:Debug>,-g,-O2>
         -o "${compiledPath}"
         -depfile "${depfile}"
      ${finishCommand}
      DEPENDS "${sourcePath}"
      DEPFILE "${depfile}"
      COMMENT "Compiling shader ${outputName}"
      VERBATIM
      COMMAND_EXPAND_LISTS
   )

   set(outputs ${${outputsVariable}})
   list(APPEND outputs "${outputPath}")
   set(${outputsVariable} ${outputs} PARENT_SCOPE)
endfunction()

# pikzel_add_shader(<target> <source.slang> ENTRY_POINTS <name>... [INCLUDE_DIRECTORIES <dir>...])
#
# Compiles the named entry points of a Slang source file into
# <runtime output directory>/Shaders/<source>.<entry point>.spv (and .dxil when D3D12 is
# enabled), and makes <target> depend on the results, so the shaders are rebuilt whenever
# their source (or any file it imports) changes. For example
#
#    pikzel_add_shader(HelloTriangle Triangle.slang ENTRY_POINTS VertexMain FragmentMain)
#
# produces Triangle.VertexMain.spv and Triangle.FragmentMain.spv, which are loaded with
# Shader(device, "Triangle", "VertexMain") and Shader(device, "Triangle", "FragmentMain").
#
# slangc finds modules a source imports next to it. INCLUDE_DIRECTORIES adds further places to
# look, such as the engine's shader directory for a test shader that imports Pbr.
#
# The compiled files are recorded on <target>, in its PKZL_SHADER_FILES property, relative to the
# runtime output directory (Shaders/Triangle.VertexMain.spv), so that the build can say which
# shaders a program needs (see cmake/PlayerFiles.cmake).
function(pikzel_add_shader target source)
   cmake_parse_arguments(PARSE_ARGV 2 arg "" "" "ENTRY_POINTS;INCLUDE_DIRECTORIES")
   if(NOT arg_ENTRY_POINTS)
      message(FATAL_ERROR "pikzel_add_shader(${target} ${source}): ENTRY_POINTS must list at least one entry point")
   endif()

   if(CMAKE_RUNTIME_OUTPUT_DIRECTORY)
      set(outputDirectory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Shaders")
   else()
      set(outputDirectory "${CMAKE_CURRENT_BINARY_DIR}/Shaders")
   endif()

   cmake_path(ABSOLUTE_PATH source NORMALIZE OUTPUT_VARIABLE sourcePath)
   cmake_path(GET source STEM name)

   set(outputs "")
   foreach(entryPoint IN LISTS arg_ENTRY_POINTS)
      _pikzel_compile_shader_entry_point("${sourcePath}" ${entryPoint} spirv "${outputDirectory}/${name}.${entryPoint}.spv" outputs "${arg_INCLUDE_DIRECTORIES}")
      set_property(TARGET ${target} APPEND PROPERTY PKZL_SHADER_FILES "Shaders/${name}.${entryPoint}.spv")
      if(PKZL_ENABLE_D3D12)
         _pikzel_compile_shader_entry_point("${sourcePath}" ${entryPoint} dxil "${outputDirectory}/${name}.${entryPoint}.dxil" outputs "${arg_INCLUDE_DIRECTORIES}")
         set_property(TARGET ${target} APPEND PROPERTY PKZL_SHADER_FILES "Shaders/${name}.${entryPoint}.dxil")
      endif()
   endforeach()

   # The .slang file is listed as a (non-compiled) source so it shows up in IDE projects.
   target_sources(${target} PRIVATE ${source})
   set_source_files_properties(${source} PROPERTIES HEADER_FILE_ONLY ON)

   set(shaderTarget ${target}_${name}_Shaders)
   add_custom_target(${shaderTarget} DEPENDS ${outputs})
   set_target_properties(${shaderTarget} PROPERTIES FOLDER "Shaders")
   add_dependencies(${target} ${shaderTarget})
endfunction()
