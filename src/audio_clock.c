#include "audio_clock.h"

#include <time.h>

static volatile int64_t clock_us = -1;
static volatile int64_t clock_ns = 0;

static int64_t mono_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

void audio_clock_reset(void) {
    __atomic_store_n(&clock_us, (int64_t)-1, __ATOMIC_RELAXED);
}

void audio_clock_update(int64_t frames_written, int64_t delay_frames, int rate) {
    if (rate <= 0) return;
    int64_t pos = frames_written - delay_frames;
    if (pos < 0) pos = 0;
    int64_t us = pos * 1000000LL / rate;
    __atomic_store_n(&clock_ns, mono_ns(), __ATOMIC_RELAXED);
    __atomic_store_n(&clock_us, us, __ATOMIC_RELAXED);
}

double audio_playback_ms(void) {
    int64_t v = __atomic_load_n(&clock_us, __ATOMIC_RELAXED);
    if (v < 0) return -1.0;
    // Between reports, playback keeps moving; extrapolate from the last
    // reported position so the clock has sub-buffer resolution and does not
    // freeze when the decoder thread finishes before the buffer drains.
    int64_t t = __atomic_load_n(&clock_ns, __ATOMIC_RELAXED);
    int64_t extra = (mono_ns() - t) / 1000;
    if (extra < 0) extra = 0;
    return (double)(v + extra) / 1000.0;
}
