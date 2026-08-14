# Confirms the installed binary carries the build tag stamped by this build.
# Uses file(STRINGS) rather than the strings(1) tool so it works on Windows too.
if(NOT EXISTS "${BINARY}")
    message(WARNING "-- WARNING: no installed binary found at ${BINARY}")
    return()
endif()

file(STRINGS "${BINARY}" _hits REGEX "DomeWarpBuild:${TAG}")
if(_hits)
    message(STATUS "-- Verified: installed binary is build ${TAG}")
else()
    message(WARNING
        "-- WARNING: installed binary does not carry build tag DomeWarpBuild:${TAG}\n"
        "   It may be a stale copy, or Resolve was running during install.")
endif()
