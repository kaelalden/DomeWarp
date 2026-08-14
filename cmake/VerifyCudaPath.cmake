# Fails the build when CUDA was enabled at configure time but the CUDA branch
# is absent from the binary.
#
# This is not hypothetical: src/DomeWarpKernel.cu compiles and links whether or
# not DW_ENABLE_CUDA is defined for src/DomeWarpPlugin.cpp. When the compile
# definition was missing, the configure summary still reported "CUDA path : ON",
# the kernel still built, the plug-in still loaded, and it rendered entirely on
# the CPU with no error anywhere. Checking the input is not enough; check that
# the marker survived into the output.
if(NOT EXISTS "${BINARY}")
    message(FATAL_ERROR "No binary at ${BINARY}")
endif()

file(STRINGS "${BINARY}" _hits REGEX "DomeWarpCuda:enabled")
if(_hits)
    message(STATUS "-- Verified: CUDA branch is compiled into the plug-in")
else()
    message(FATAL_ERROR
        "CUDA is enabled but the built plug-in does not contain the CUDA "
        "branch.\n"
        "   DW_ENABLE_CUDA is not reaching src/DomeWarpPlugin.cpp -- check "
        "target_compile_definitions in CMakeLists.txt.")
endif()
