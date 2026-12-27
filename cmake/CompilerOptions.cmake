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

# Sanitizers (PKZL_ENABLE_SANITIZERS) build checks into the program that report mistakes as it runs:
#
#  - AddressSanitizer: reads and writes outside an allocation or after it was freed, and leaks.
#  - UndefinedBehaviorSanitizer: signed overflow, misaligned pointers, out-of-range shifts and the like.
#
# AddressSanitizer is applied to third-party code too, unlike the settings above, so it is set here,
# before Dependencies.cmake adds any. A library could otherwise be handed a bad pointer by the
# engine and misuse it unseen, and a std::vector that crosses between instrumented code and code that
# is not gives false reports. UndefinedBehaviorSanitizer is only for Pikzel's targets (see the function
# below), as what it finds in a library is not ours to fix.
if(PKZL_ENABLE_SANITIZERS)
   if(MSVC)
      message(FATAL_ERROR "PKZL_ENABLE_SANITIZERS is only supported with GCC and Clang")
   endif()
   # Without optimisation the checks make a program several times slower. A frame pointer is what the
   # stack traces in the reports are found by.
   add_compile_options(-fsanitize=address -fno-omit-frame-pointer -O1)
   add_link_options(-fsanitize=address,undefined)
endif()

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

      # CMake turns incremental linking on for Debug and RelWithDebInfo builds. It is suspected of
      # intermittent "LNK1235: corrupt or invalid COFF symbol table" errors on libraries that are
      # sound, and of leaving old code in an exe. Full links take only a few seconds longer.
      # This has no effect on static libraries, which are not linked.
      target_link_options(${target} PRIVATE /INCREMENTAL:NO)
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
      if(PKZL_ENABLE_SANITIZERS)
         # By default undefined behaviour is reported and the program carries on, so a test would still
         # pass. With no recovery the program ends there with an error, as it does for AddressSanitizer.
         target_compile_options(${target} PRIVATE -fsanitize=undefined -fno-sanitize-recover=undefined)
      endif()
   endif()
endfunction()
