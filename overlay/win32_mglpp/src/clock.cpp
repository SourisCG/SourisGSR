#include <mgl/system/clock.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace {
    double clock_get_monotonic_seconds() {
        static LARGE_INTEGER frequency = {};
        static bool frequency_initialized = false;
        if(!frequency_initialized) {
            QueryPerformanceFrequency(&frequency);
            frequency_initialized = true;
        }

        LARGE_INTEGER counter;
        QueryPerformanceCounter(&counter);
        if(frequency.QuadPart <= 0)
            return 0.0;
        return (double)counter.QuadPart / (double)frequency.QuadPart;
    }
}

extern "C" {

void mgl_clock_init(mgl_clock *self) {
    self->captured_seconds = clock_get_monotonic_seconds();
}

double mgl_clock_restart(mgl_clock *self) {
    const double new_time_seconds = clock_get_monotonic_seconds();
    const double elapsed_time_seconds = new_time_seconds - self->captured_seconds;
    self->captured_seconds = new_time_seconds;
    return elapsed_time_seconds;
}

double mgl_clock_get_elapsed_time_seconds(mgl_clock *self) {
    return clock_get_monotonic_seconds() - self->captured_seconds;
}

}
