# Catches identifiers that are legal C++ but reserved type names in Metal
# Shading Language. Without this, the mistake only surfaces when the shader is
# compiled at first render, far from the build that introduced it.

set(_reserved "half|half2|half3|half4|uint|ushort|uchar|sampler|texture2d|threadgroup|atomic_int|packed_float3|vertex|fragment")

foreach(_f "${SOURCE}")
    file(READ "${_f}" _txt)
    string(REGEX MATCHALL "(float|int|bool|uint|double)[ \t]+(${_reserved})[ \t]*[;,=)]" _hits "${_txt}")
    if(_hits)
        message(FATAL_ERROR
            "MSL reserved-word collision in ${_f}:\n"
            "  ${_hits}\n"
            "These compile as C++ but are type keywords in Metal. Rename them.")
    endif()
endforeach()

message(STATUS "MSL reserved-word lint: clean")
