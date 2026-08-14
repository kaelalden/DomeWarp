// ============================================================================
//  DomeWarpLog.h -- diagnostics that cannot be swallowed by the host.
//
//  Two levels:
//    dwLog   -- failures. Always written. The log file exists only if
//               something went wrong, which makes its presence meaningful.
//    dwTrace -- diagnostics. Silent unless the DW_LOG environment variable
//               is set to something other than 0. Left permanently in the
//               source: these are the probes that found the CUDA path being
//               preprocessed out, and they cost nothing when disabled.
//
//  To collect a trace: set DW_LOG=1, relaunch the host, reproduce, then send
//    macOS / Linux:  /tmp/DomeWarp.log
//    Windows:        %TEMP%\DomeWarp.log
//
//  Lines are stamped with the process id; hosts load the binary into more
//  than one process and they do not all report the same GPU capabilities.
// ============================================================================
#ifndef DOMEWARP_LOG_H
#define DOMEWARP_LOG_H

#include <cstdio>
#include <cstdarg>
#include <cstdlib>

#ifdef _WIN32
  #include <process.h>
  #define DW_GETPID _getpid
#else
  #include <unistd.h>
  #define DW_GETPID getpid
#endif

#ifndef DW_VERSION_STRING
  #define DW_VERSION_STRING "dev"
#endif
#ifndef DW_BUILD_TAG
  #define DW_BUILD_TAG "DomeWarpBuild:dev"
#endif

inline const char *dwLogPath()
{
#ifdef _WIN32
    static char sPath[512] = {0};
    if (!sPath[0])
    {
        const char *tmp = std::getenv("TEMP");
        if (!tmp) tmp = std::getenv("TMP");
        if (!tmp) tmp = "C:";
        std::snprintf(sPath, sizeof(sPath), "%s\\DomeWarp.log", tmp);
    }
    return sPath;
#else
    return "/tmp/DomeWarp.log";
#endif
}

// Checked once. Set DW_LOG=1 before launching the host to enable tracing.
inline bool dwTraceEnabled()
{
    static int sOn = -1;
    if (sOn < 0)
    {
        const char *v = std::getenv("DW_LOG");
        sOn = (v && v[0] && v[0] != '0') ? 1 : 0;
    }
    return sOn != 0;
}

inline void dwLogV(const char *fmt, va_list ap)
{
    static FILE *sFile = 0;
    static bool  sTried = false;
    if (!sTried) { sTried = true; sFile = std::fopen(dwLogPath(), "a"); }
    if (!sFile) return;

    std::fprintf(sFile, "[pid %d] ", (int)DW_GETPID());
    std::vfprintf(sFile, fmt, ap);
    std::fflush(sFile);
}

// Failures. Always recorded.
inline void dwLog(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    dwLogV(fmt, ap);
    va_end(ap);
}

// Diagnostics. Recorded only when DW_LOG is set.
inline void dwTrace(const char *fmt, ...)
{
    if (!dwTraceEnabled()) return;
    va_list ap;
    va_start(ap, fmt);
    dwLogV(fmt, ap);
    va_end(ap);
}

#endif
