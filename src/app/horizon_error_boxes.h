#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace pgn::app {

// A program that crashes must end at once. Windows can otherwise keep it alive behind
// an error box until somebody clicks OK, and Horizon cannot restart it meanwhile.
// Every program that Horizon starts inherits this setting.
inline void endCrashedProgramsAtOnce()
{
#ifdef _WIN32
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
}

} // namespace pgn::app
