//
// system_utils_amiga.cpp: Implementation of the OS-specific functions ANGLE needs on ARiAOS4
//

#include "common/debug.h"
#include "system_utils.h"

#include <stdlib.h>
#include <time.h>

namespace angle
{
std::string GetEnvironmentVar(const char *variableName)
{
    const char *value = getenv(variableName);
    return value == nullptr ? std::string() : std::string(value);
}

Optional<std::string> GetTempDirectory()
{
    return std::string("T:");
}

bool IsDebuggerAttached()
{
    return false;
}

void BreakDebugger()
{
    abort();
}

double GetCurrentSystemTime()
{
    struct timespec currentTime;
    clock_gettime(CLOCK_MONOTONIC, &currentTime);
    return currentTime.tv_sec + currentTime.tv_nsec * 1e-9;
}

void SetCurrentThreadName(const char *) {}
}  // namespace angle
