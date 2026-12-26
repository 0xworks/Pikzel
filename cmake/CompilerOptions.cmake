# Compiler settings shared by every Pikzel target.
#
# Applied per target (rather than through global CMAKE_CXX_FLAGS) so that third-party
# code pulled in by Dependencies.cmake is not built with our warning level.
#
# With MSVC, warnings are errors, so that they are fixed as they appear rather than piling up.
# To build in spite of them, such as with a newer compiler that warns about more, configure with
# --compile-no-warning-as-error. GCC and Clang are left to warn, as they warn about
# different things and may be of any version, except on GitHub Actions, where the Linux workflow
# makes warnings errors.

function(pikzel_set_compile_options target)
   target_compile_features(${target} PUBLIC cxx_std_23)

   if(MSVC)
      target_compile_options(
         ${target}
         PRIVATE
            /W4             # high warning level
            /wd4324         # "structure was padded due to alignment specifier": expected of any struct holding RTM types
            /permissive-    # standards-conforming mode
            /utf-8          # source and execution character sets are UTF-8
            /Zc:__cplusplus # report the real language version in __cplusplus
            /Zc:preprocessor # standards-conforming preprocessor
            /MP             # parallel compilation within a target (MSBuild generators)
      )
      target_compile_definitions(
         ${target}
         PRIVATE
            NOMINMAX            # stop <windows.h> defining min/max macros
            WIN32_LEAN_AND_MEAN # trim rarely used parts of <windows.h>
      )
      set_target_properties(${target} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
   else()
      target_compile_options(
         ${target}
         PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            # Warns whenever a designated initialiser leaves out a field, which is how settings
            # structs are meant to be used: the fields left out take their defaults.
            -Wno-missing-field-initializers
            # Warns that a template given an RTM type, such as std::vector<rtm::vector4f>, ignores
            # the attributes of the SIMD type beneath it, which makes no difference to the engine.
            -Wno-ignored-attributes
      )
   endif()
endfunction()
