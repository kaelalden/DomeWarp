cmake_minimum_required(VERSION 3.20)
project(DomeWarp VERSION 0.11.0 LANGUAGES CXX)

# Bump the version above and nothing else: it drives the log banner, the OFX
# plug-in version (which invalidates Resolve's descriptor cache) and the
# post-install verification below.

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(APPLE)
    # Apple Silicon only. Intel is deliberately not supported, so no universal
    # binaries are produced.
    set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Target architectures")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()

# ---------------------------------------------------------------- OpenFX SDK --
# Pinned to a known-good commit. Bump deliberately, never implicitly.
set(OFX_SDK_COMMIT "3de640d6f645fe6e346acd57e568d8b0a5ae4574")
set(OFX_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/extern/openfx"
    CACHE PATH "Location of the OpenFX SDK checkout")

if(NOT EXISTS "${OFX_SDK_DIR}/Support/Library/ofxsImageEffect.cpp")
    message(STATUS "OpenFX SDK not found. Cloning into ${OFX_SDK_DIR} ...")
    execute_process(
        COMMAND git clone https://github.com/AcademySoftwareFoundation/openfx.git "${OFX_SDK_DIR}"
        RESULT_VARIABLE _clone_result)
    if(NOT _clone_result EQUAL 0)
        message(FATAL_ERROR
            "Failed to clone the OpenFX SDK.\n"
            "Clone it manually then re-run cmake:\n"
            "  git clone https://github.com/AcademySoftwareFoundation/openfx.git ${OFX_SDK_DIR}")
    endif()
    execute_process(COMMAND git -C "${OFX_SDK_DIR}" checkout --quiet ${OFX_SDK_COMMIT})
endif()

file(GLOB OFX_SUPPORT_SOURCES "${OFX_SDK_DIR}/Support/Library/*.cpp")
if(NOT OFX_SUPPORT_SOURCES)
    message(FATAL_ERROR "No Support library sources found under ${OFX_SDK_DIR}")
endif()

# ------------------------------------------------------------ GPU detection --
# Metal on Apple, CUDA anywhere nvcc is present. Neither is required; without
# both, the plug-in still works through the CPU path.
set(DW_ENABLE_METAL OFF)
if(APPLE)
    set(DW_ENABLE_METAL ON)
endif()

set(DW_ENABLE_CUDA OFF)
include(CheckLanguage)
check_language(CUDA)
if(CMAKE_CUDA_COMPILER)
    enable_language(CUDA)
    set(CMAKE_CUDA_STANDARD 14)
    set(CMAKE_CUDA_STANDARD_REQUIRED ON)
    if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
        # Maxwell through Ada. Trim this to shorten build times.
        set(CMAKE_CUDA_ARCHITECTURES 52 61 70 75 86 89)
    endif()
    set(DW_ENABLE_CUDA ON)
    message(STATUS "CUDA found: ${CMAKE_CUDA_COMPILER}")
else()
    message(STATUS "CUDA not found; building without the CUDA render path")
endif()

# ------------------------------------------------------------ Metal shader --
# The kernel is compiled at runtime from embedded source, so DomeWarpCore.h and
# DomeWarpKernel.metal are concatenated into one C string at build time. There
# is exactly one copy of the geometry in the project.
set(DW_MSL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/DomeWarpKernelSource.h")
set(DW_MSL_PLAIN  "${CMAKE_CURRENT_BINARY_DIR}/DomeWarpKernel.generated.metal")

add_custom_command(
    OUTPUT  "${DW_MSL_HEADER}" "${DW_MSL_PLAIN}"
    COMMAND ${CMAKE_COMMAND}
            -DCORE=${CMAKE_CURRENT_SOURCE_DIR}/src/DomeWarpCore.h
            -DKERNEL=${CMAKE_CURRENT_SOURCE_DIR}/src/DomeWarpKernel.metal
            -DOUT=${DW_MSL_HEADER}
            -DOUT_METAL=${DW_MSL_PLAIN}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedMSL.cmake"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/DomeWarpCore.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/DomeWarpKernel.metal"
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedMSL.cmake"
    COMMENT "Embedding Metal shader source"
    VERBATIM)

add_custom_target(DomeWarpMSL DEPENDS "${DW_MSL_HEADER}")

# --------------------------------------------------- build-time shader check --
# The shader is compiled at runtime by newLibraryWithSource, so MSL errors would
# otherwise only appear once the plug-in renders inside Resolve. On macOS the
# Metal compiler is right there, so compile it during the build instead.
set(DW_METAL_VERIFY OFF)
if(APPLE)
    find_program(DW_XCRUN xcrun)
    if(DW_XCRUN)
        # Run the compiler rather than just locating it: xcrun finds the metal
        # shim even when the Metal Toolchain component has not been downloaded,
        # and only executing it shows whether it will really work.
        execute_process(COMMAND ${DW_XCRUN} -sdk macosx metal --version
                        RESULT_VARIABLE _metal_rc OUTPUT_QUIET ERROR_QUIET)
        if(_metal_rc EQUAL 0)
            set(DW_METAL_VERIFY ON)
        endif()
    endif()
endif()

if(DW_METAL_VERIFY)
    add_custom_command(
        OUTPUT  "${CMAKE_BINARY_DIR}/DomeWarpKernel.air"
        COMMAND ${DW_XCRUN} -sdk macosx metal -c "${DW_MSL_PLAIN}"
                -o "${CMAKE_BINARY_DIR}/DomeWarpKernel.air"
        DEPENDS "${DW_MSL_PLAIN}"
        COMMENT "Verifying Metal shader compiles"
        VERBATIM)
    add_custom_target(DomeWarpShaderCheck DEPENDS "${CMAKE_BINARY_DIR}/DomeWarpKernel.air")
    message(STATUS "Metal shader will be verified at build time")
else()
    add_custom_target(DomeWarpShaderCheck)
    if(APPLE)
        message(WARNING "Metal compiler not usable (is the Metal Toolchain installed? xcodebuild -downloadComponent MetalToolchain); shader errors will only appear at render time")
    endif()
endif()

# Fail the build, not the first render, on Metal reserved-word collisions.
foreach(_lint_file src/DomeWarpCore.h src/DomeWarpKernel.metal)
    execute_process(
        COMMAND ${CMAKE_COMMAND}
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${_lint_file}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/LintMSL.cmake
        RESULT_VARIABLE _lint_rc
        ERROR_VARIABLE  _lint_err)
    if(NOT _lint_rc EQUAL 0)
        message(FATAL_ERROR "MSL lint failed for ${_lint_file}:\n${_lint_err}")
    endif()
endforeach()

set(DW_SOURCES src/DomeWarpPlugin.cpp src/DomeWarpCore.h)
if(DW_ENABLE_METAL)
    list(APPEND DW_SOURCES src/DomeWarpMetal.mm src/DomeWarpMetal.h "${DW_MSL_HEADER}")
endif()
if(DW_ENABLE_CUDA)
    list(APPEND DW_SOURCES src/DomeWarpKernel.cu src/DomeWarpCuda.h)
endif()

# -------------------------------------------------------------- the plug-in --
add_library(DomeWarp MODULE
    ${DW_SOURCES}
    ${OFX_SUPPORT_SOURCES})

target_compile_definitions(DomeWarp PRIVATE
    DW_VERSION_STRING="${PROJECT_VERSION}"
    DW_BUILD_TAG="DomeWarpBuild:${PROJECT_VERSION}"
    DW_PLUGIN_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    DW_PLUGIN_VERSION_MINOR=${PROJECT_VERSION_MINOR})

target_include_directories(DomeWarp PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${OFX_SDK_DIR}/include"
    "${OFX_SDK_DIR}/Support/include")

# An .ofx file is just a dynamic library with a different extension.
set_target_properties(DomeWarp PROPERTIES
    PREFIX ""
    SUFFIX ".ofx"
    BUNDLE OFF)

add_dependencies(DomeWarp DomeWarpMSL DomeWarpShaderCheck)

# The kernel compiles whether or not this is defined, so a missing definition
# here silently strips the CUDA branch out of the plug-in and leaves a working
# kernel with nothing calling it.
if(DW_ENABLE_CUDA)
    target_compile_definitions(DomeWarp PRIVATE DW_ENABLE_CUDA)
    add_custom_command(TARGET DomeWarp POST_BUILD
        COMMAND ${CMAKE_COMMAND}
                -DBINARY=$<TARGET_FILE:DomeWarp>
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/VerifyCudaPath.cmake
        VERBATIM)
endif()

if(APPLE)
    target_compile_definitions(DomeWarp PRIVATE DW_ENABLE_METAL)
    target_include_directories(DomeWarp PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    set_source_files_properties(src/DomeWarpMetal.mm PROPERTIES
        COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(DomeWarp PRIVATE
        "-framework Metal"
        "-framework Foundation"
        "-framework CoreFoundation")
endif()

# Native code for Turing, Ampere and Ada. Blackwell (RTX 50-series, sm_120)
# needs CUDA 12.8+. Without native code a GPU falls back to JIT-compiling PTX,
# which fails when the PTX is newer than the driver.
set(DW_CUDA_ARCHS 75 86 89)
if(CMAKE_CUDA_COMPILER_VERSION VERSION_GREATER_EQUAL 12.8)
    list(APPEND DW_CUDA_ARCHS 120)
endif()
set_property(TARGET DomeWarp PROPERTY CUDA_ARCHITECTURES ${DW_CUDA_ARCHS})


if(MSVC)
    target_compile_options(DomeWarp PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W3>)
    target_compile_definitions(DomeWarp PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    # Scope the warning flags to C++ so nvcc is not handed them.
    target_compile_options(DomeWarp PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-Wall>
        $<$<COMPILE_LANGUAGE:CXX>:-Wno-unused-parameter>)
endif()

# ------------------------------------------------------------- bundle layout --
# OpenFX 1.5: macOS uses Contents/MacOS for every architecture, with no arm64
# subfolder. Windows and Linux name theirs explicitly.
if(APPLE)
    set(DW_ARCH_DIR "MacOS")
elseif(WIN32)
    set(DW_ARCH_DIR "Win64")
else()
    set(DW_ARCH_DIR "Linux-x86-64")
endif()

set(DW_BUNDLE "${CMAKE_BINARY_DIR}/DomeWarp.ofx.bundle")

add_custom_command(TARGET DomeWarp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DW_BUNDLE}/Contents/${DW_ARCH_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy
            "$<TARGET_FILE:DomeWarp>"
            "${DW_BUNDLE}/Contents/${DW_ARCH_DIR}/DomeWarp.ofx"
    COMMAND ${CMAKE_COMMAND} -E echo "Built bundle: ${DW_BUNDLE}"
    VERBATIM)

if(APPLE)
    add_custom_command(TARGET DomeWarp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
                "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
                "${DW_BUNDLE}/Contents/Info.plist"
        VERBATIM)
endif()

# -------------------------------------------------------------------- tests --
option(DOMEWARP_BUILD_TESTS "Build the geometry test suite" ON)

if(DOMEWARP_BUILD_TESTS)
    enable_testing()

    add_executable(test_core tests/test_core.cpp)
    target_include_directories(test_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME geometry COMMAND test_core)

    # Renders contact sheets to the build directory for eyeballing the geometry.
    add_executable(render_test tests/render_test.cpp)
    target_include_directories(render_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
endif()

# ------------------------------------------------------------------ install --
# Needs root because /Library/OFX is system-wide:
#   sudo cmake --build build --target install-plugin
if(APPLE)
    set(DW_INSTALL_DIR "/Library/OFX/Plugins")
elseif(WIN32)
    set(DW_INSTALL_DIR "C:/Program Files/Common Files/OFX/Plugins")
else()
    set(DW_INSTALL_DIR "/usr/OFX/Plugins")
endif()

# Needs elevation because the plug-in directory is system-wide:
#   macOS / Linux:  sudo cmake --build build --target install-plugin
#   Windows:        run from an Administrator shell
add_custom_target(install-plugin
    COMMAND ${CMAKE_COMMAND} -E echo
            "-- Installing. Quit DaVinci Resolve first, or it will keep the old binary loaded."
    COMMAND ${CMAKE_COMMAND} -E make_directory "${DW_INSTALL_DIR}"
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${DW_INSTALL_DIR}/DomeWarp.ofx.bundle"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${DW_BUNDLE}" "${DW_INSTALL_DIR}/DomeWarp.ofx.bundle"
    COMMAND ${CMAKE_COMMAND}
            -DBINARY=${DW_INSTALL_DIR}/DomeWarp.ofx.bundle/Contents/${DW_ARCH_DIR}/DomeWarp.ofx
            -DTAG=${PROJECT_VERSION}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/VerifyInstall.cmake
    DEPENDS DomeWarp
    VERBATIM)

if(APPLE)
    # Unsigned bundles are quarantined by Gatekeeper and silently ignored.
    add_custom_command(TARGET install-plugin POST_BUILD
        COMMAND sh -c "xattr -dr com.apple.quarantine '${DW_INSTALL_DIR}/DomeWarp.ofx.bundle' || true"
        COMMAND sh -c "rm -f '/Library/Application Support/Blackmagic Design/DaVinci Resolve/.ofxinit' && echo '-- Cleared Resolve OFX descriptor cache' || true"
        VERBATIM)
endif()

# ----------------------------------------------------------------- summary ---
message(STATUS "DomeWarp ${PROJECT_VERSION}")
message(STATUS "  Metal path : ${DW_ENABLE_METAL}")
message(STATUS "  CUDA path  : ${DW_ENABLE_CUDA}")
message(STATUS "  bundle     : Contents/${DW_ARCH_DIR}")
message(STATUS "  install to : ${DW_INSTALL_DIR}")
