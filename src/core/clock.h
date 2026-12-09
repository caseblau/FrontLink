// Wall-clock seconds since the process started (QueryPerformanceCounter). Network code never calls this itself: every
// update takes `now` as an argument, so tests can drive time by hand and runs are reproducible.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace fl {

inline double now_seconds(void)
{
    static LARGE_INTEGER freq, start;
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
    }
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - start.QuadPart) / (double)freq.QuadPart;
}

}  // namespace fl
