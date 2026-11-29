#define _GNU_SOURCE
#include "frame_engine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <pthread.h>

void frame_config_default(FrameConfig *c) {
    memset(c, 0, sizeof *c);
    c->refresh_hz = 100.0;
    c->dmx_hz = 40.0;
}

int frame_show_prepare(FrameShow *s, const ClsFrames *f, const Rig *r,
                       const FrameConfig *cfg, char *err, size_t errlen) {
    memset(s, 0, sizeof *s);
    if (!f || !r) {
        if (err && errlen) snprintf(err, errlen, "no frames or rig");
        return -1;
    }
    if (rig_bind(r, f, &s->bound, err, errlen) < 0) return -1;
    if (s->bound.pwm_used == 0 && s->bound.dmx_used == 0) {
        if (err && errlen)
            snprintf(err, errlen, "the rig maps none of this show's channels "
                                  "(check fixture names or use a rig with channel indices)");
        return -1;
    }
    s->frames = f;
    s->rig = r;
    s->cfg = cfg ? *cfg : (FrameConfig){ 100.0, 40.0, 0 };
    if (s->cfg.refresh_hz < 10 || s->cfg.refresh_hz > 500) s->cfg.refresh_hz = 100;
    if (s->cfg.dmx_hz < 1 || s->cfg.dmx_hz > 44) s->cfg.dmx_hz = 40;

    if (s->bound.pwm_used > r->pwm_channels)
        s->bound.pwm_used = r->pwm_channels;
    return 0;
}

int frame_show_sample(const FrameShow *s, uint32_t t_ms,
                      double pct[RIG_PWM_CHANNELS], int sw[RIG_PWM_CHANNELS],
                      uint8_t slots[RIG_DMX_SLOTS + 1]) {
    if (!s || !s->frames) return 0;
    int mapped = 0;
    for (int c = 0; c < RIG_PWM_CHANNELS; c++) {
        pct[c] = 0.0;
        sw[c] = 0;
    }
    memset(slots, 0, (RIG_DMX_SLOTS + 1));

    for (int c = 0; c < RIG_PWM_CHANNELS; c++) {
        int idx = s->bound.pwm_index[c];
        if (idx < 0) continue;
        uint16_t v = clsframes_value(s->frames, t_ms, idx);
        if (s->bound.pwm_switch[c]) {
            sw[c] = 1;
            pct[c] = v >= 32768 ? 100.0 : 0.0;
        } else {
            pct[c] = v / 65535.0 * 100.0;
        }
        mapped++;
    }
    for (int slot = 1; slot <= s->bound.dmx_used; slot++) {
        int idx = s->bound.dmx_index[slot];
        if (idx < 0) continue;
        uint16_t v = clsframes_value(s->frames, t_ms, idx);
        if (s->bound.dmx_switch[slot]) v = v >= 32768 ? 65535 : 0;
        slots[slot] = (uint8_t)((v + 128u) / 257u);   // 16-bit -> 8-bit, rounded
        mapped++;
    }
    return mapped;
}

static int64_t mono_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void sleep_until_ns(int64_t t) {
    struct timespec ts = { t / 1000000000LL, t % 1000000000LL };
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
}

static double mono_clock(void *ctx) {
    int64_t *start = ctx;
    return (*start > 0) ? (double)(mono_ns() - *start) / 1e6 : 0.0;
}

void frame_show_monotonic_clock(FrameShow *s) {
    static int64_t start;
    start = mono_ns();
    s->clock_ctx = &start;
    s->clock_ms = mono_clock;
}

// DMX runs on its own thread. A 512-slot frame takes ~23 ms on the wire, so
// sending it from the PWM loop would stutter the train lights; here a slow or
// even blocked serial write cannot delay a PWM tick.
typedef struct {
    FrameShow   *show;
    volatile int done;
} DmxRunner;

static void *dmx_thread_fn(void *arg) {
    DmxRunner *r = arg;
    FrameShow *s = r->show;
    const int64_t period = (int64_t)(1e9 / s->cfg.dmx_hz);
    const uint32_t dur = s->frames->duration_ms;
    double pct[RIG_PWM_CHANNELS];
    int sw[RIG_PWM_CHANNELS];
    uint8_t slots[RIG_DMX_SLOTS + 1];
    int64_t t0 = mono_ns();

    for (int64_t k = 0;; k++) {
        if (r->done) break;
        if (s->stop_flag && *s->stop_flag) break;

        double t = s->clock_ms ? s->clock_ms(s->clock_ctx) : -1;
        if (t < 0) t = 0;
        if (t >= (double)dur) t = dur > 0 ? (double)(dur - 1) : 0;

        frame_show_sample(s, (uint32_t)t, pct, sw, slots);
        s->dmx_out(s->dmx_ctx, slots);

        sleep_until_ns(t0 + (k + 1) * period);
    }
    return NULL;
}

void *frame_show_thread(void *arg) {
    FrameShow *s = arg;
    if (!s || !s->frames) return NULL;
    if (!s->clock_ms) frame_show_monotonic_clock(s);

    const int64_t period = (int64_t)(1e9 / s->cfg.refresh_hz);
    const uint32_t dur = s->frames->duration_ms;
    double pct[RIG_PWM_CHANNELS];
    int sw[RIG_PWM_CHANNELS];
    uint8_t slots[RIG_DMX_SLOTS + 1];

    DmxRunner runner = { s, 0 };
    pthread_t dmx_tid;
    int have_dmx = 0;
    if (s->dmx_out)
        have_dmx = pthread_create(&dmx_tid, NULL, dmx_thread_fn, &runner) == 0;

    int64_t t0 = mono_ns();
    int finished = 0;

    for (int64_t k = 0; !finished; k++) {
        sleep_until_ns(t0 + k * period);
        if (s->stop_flag && *s->stop_flag) break;

        double t = s->clock_ms ? s->clock_ms(s->clock_ctx) : -1;
        if (t < 0) t = 0;                       // wait for audio to start
        if (t >= (double)dur) {
            t = dur > 0 ? (double)(dur - 1) : 0;
            finished = 1;
        }

        frame_show_sample(s, (uint32_t)t, pct, sw, slots);
        if (s->pwm_out) s->pwm_out(s->pwm_ctx, pct, sw, s->bound.pwm_used);
    }

    runner.done = 1;
    if (have_dmx) pthread_join(dmx_tid, NULL);
    return NULL;
}
