#ifndef MGL_CLOCK_H
#define MGL_CLOCK_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double captured_seconds;
} mgl_clock;

void mgl_clock_init(mgl_clock *self);
/* Returns the elapsed time in seconds since the last restart or init, before resetting the clock */
double mgl_clock_restart(mgl_clock *self);
double mgl_clock_get_elapsed_time_seconds(mgl_clock *self);

#ifdef __cplusplus
}
#endif

#endif /* MGL_CLOCK_H */
