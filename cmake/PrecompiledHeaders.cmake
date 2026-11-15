# Precompiled headers for the larger Pikzel targets.
#
# A precompiled header (PCH) is parsed once per target and its compiled state reused by every
# source file in that target. It pays off for headers that are large, rarely change and are
# included almost everywhere: the standard library, RTM, EnTT and spdlog. Measured on a
# 32-thread Windows debug build, it roughly halved a full rebuild of the engine's own code
# (25 s to 13.5 s) and took about a second off a single-file edit.
#
# The list deliberately holds only third-party headers. An engine header in the PCH would
# force every file in the target to recompile whenever it changed, which is the opposite of
# what we want.
#
# CMake force-includes the PCH into every source file, so a file that forgets an #include can
# still compile with PCH on. Each file must still include what it uses: the codebase is meant
# to be read, and a file's includes are part of what it tells the reader. Configure with
# PKZL_USE_PCH=OFF to check for missing includes.
#
# Small targets (the examples and the asset compiler, with one or two source files each) do not
# use a PCH: building it would cost more than it saves.

set(PIKZEL_PCH_HEADERS
   <algorithm>
   <any>
   <array>
   <cmath>
   <cstddef>
   <cstdint>
   <filesystem>
   <format>
   <functional>
   <map>
   <memory>
   <numbers>
   <optional>
   <span>
   <stdexcept>
   <string>
   <string_view>
   <unordered_map>
   <utility>
   <vector>
   <rtm/matrix3x4f.h>
   <rtm/matrix4x4f.h>
   <rtm/quatf.h>
   <rtm/vector4f.h>
   <rtm/vqvf.h>
   <entt/entity/registry.hpp>
   <spdlog/spdlog.h>
)

# Gives `target` a precompiled header made of PIKZEL_PCH_HEADERS plus any extra headers passed
# after the target name (for example <imgui.h> for the editor). Does nothing when PKZL_USE_PCH
# is off.
function(pikzel_use_precompiled_headers target)
   if(NOT PKZL_USE_PCH)
      return()
   endif()
   target_precompile_headers(${target} PRIVATE ${PIKZEL_PCH_HEADERS} ${ARGN})
endfunction()
