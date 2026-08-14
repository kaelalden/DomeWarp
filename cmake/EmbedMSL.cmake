# Concatenates DomeWarpCore.h and DomeWarpKernel.metal into a single C string
# so the shader can be compiled at runtime with newLibraryWithSource.
# One copy of the geometry, no .metallib to locate inside the bundle.

# Defend against a caller passing a quoted or empty path.
foreach(_v CORE KERNEL OUT)
    string(REPLACE "\"" "" ${_v} "${${_v}}")
endforeach()
if(NOT EXISTS "${CORE}")
    message(FATAL_ERROR "EmbedMSL: core header not found at '${CORE}'")
endif()
if(NOT EXISTS "${KERNEL}")
    message(FATAL_ERROR "EmbedMSL: kernel not found at '${KERNEL}'")
endif()

file(READ "${CORE}"   CORE_TXT)
file(READ "${KERNEL}" KERNEL_TXT)

# the kernel gets the core prepended, so drop any include of it
string(REPLACE "#include \"DomeWarpCore.h\"" "" KERNEL_TXT "${KERNEL_TXT}")

file(WRITE "${OUT}"
"// GENERATED FILE - do not edit. See cmake/EmbedMSL.cmake\n"
"#ifndef DOMEWARP_KERNEL_SOURCE_H\n"
"#define DOMEWARP_KERNEL_SOURCE_H\n"
"static const char *kDomeWarpMSLSource = R\"DWMSL(\n"
# metal_stdlib must precede the core: the core calls sin/cos/fmax through its
# portability macros, and those are declared by metal_stdlib.
"#include <metal_stdlib>\n"
"using namespace metal;\n"
"${CORE_TXT}\n"
"${KERNEL_TXT}\n"
")DWMSL\";\n"
"#endif\n")

# Plain-text copy for build-time verification with `xcrun metal`.
if(DEFINED OUT_METAL)
    file(WRITE "${OUT_METAL}"
"// GENERATED FILE - do not edit. See cmake/EmbedMSL.cmake\n"
"#include <metal_stdlib>\n"
"using namespace metal;\n"
"${CORE_TXT}\n"
"${KERNEL_TXT}\n")
endif()

message(STATUS "Embedded Metal source -> ${OUT}")
