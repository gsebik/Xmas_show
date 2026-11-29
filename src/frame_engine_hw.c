#define _GNU_SOURCE
#include "frame_engine.h"
#include "pwm_engine.h"
#include "dmx.h"
#include "audio_clock.h"

#include <stdio.h>
#include <string.h>

static void hw_pwm(void *ctx, const double pct[RIG_PWM_CHANNELS],
                   const int sw[RIG_PWM_CHANNELS], int n) {
    (void)ctx;
    pwm_write_pct(pct, sw, n);
}

static int hw_dmx(void *ctx, const uint8_t slots[RIG_DMX_SLOTS + 1]) {
    DmxOut *d = ctx;
    return dmx_send(d, 1, slots + 1, RIG_DMX_SLOTS);
}

static double audio_clock(void *ctx) {
    (void)ctx;
    return audio_playback_ms();
}

int frame_show_attach_hardware(FrameShow *s, const Rig *r, int use_audio_clock,
                               char *err, size_t errlen) {
    s->pwm_out = hw_pwm;
    s->pwm_ctx = NULL;
    s->dmx_out = NULL;
    s->dmx_ctx = NULL;

    if (r->dmx_dev[0]) {
        DmxOut *d = dmx_open(r->dmx_dev, err, errlen);
        if (!d) return -1;
        s->dmx_ctx = d;
        s->dmx_out = hw_dmx;
    }
    if (use_audio_clock) {
        s->clock_ms = audio_clock;
        s->clock_ctx = NULL;
    } else {
        frame_show_monotonic_clock(s);
    }
    return 0;
}

void frame_show_close_hardware(FrameShow *s) {
    if (!s) return;
    if (s->dmx_ctx) {
        dmx_close((DmxOut *)s->dmx_ctx);
        s->dmx_ctx = NULL;
    }
    s->dmx_out = NULL;
    s->pwm_out = NULL;
}
