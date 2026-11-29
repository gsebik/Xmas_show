#ifndef FRAME_ENGINE_H
#define FRAME_ENGINE_H

#include <stdint.h>
#include "clsframes.h"
#include "rig.h"

// Plays compiled frames through the rig patch.
//
// The engine is deliberately small: it looks up the frame for the current
// time, maps logical channels to PWM channels and DMX slots, and hands the
// result to the outputs. It does not know what a fade, flash or flourish is,
// and it does not own a second clock: the show time comes from the audio
// position when audio is playing, otherwise from a monotonic clock (bench use).

typedef struct {
    double refresh_hz;    // PWM / sample tick, default 100
    double dmx_hz;        // DMX refresh, default 40 (a 512-slot frame is ~23 ms)
    int    verbose;
} FrameConfig;

typedef struct {
    const ClsFrames *frames;
    const Rig       *rig;
    FrameConfig      cfg;
    RigBound         bound;

    // Injected outputs. NULL = that output is not present.
    void (*pwm_out)(void *ctx, const double pct[RIG_PWM_CHANNELS],
                    const int sw[RIG_PWM_CHANNELS], int n);
    void *pwm_ctx;
    int  (*dmx_out)(void *ctx, const uint8_t slots[RIG_DMX_SLOTS + 1]);
    void *dmx_ctx;

    // Show time in ms; negative means "audio has not started yet".
    double (*clock_ms)(void *ctx);
    void  *clock_ctx;

    volatile int *stop_flag;
} FrameShow;

void frame_config_default(FrameConfig *c);

// Bind the rig to the show. Returns 0, or -1 with a message in err.
int frame_show_prepare(FrameShow *s, const ClsFrames *f, const Rig *r,
                       const FrameConfig *cfg, char *err, size_t errlen);

// Fill the outputs for one show time. `pct` is 0..100 per PWM channel, `sw`
// marks hard-switch channels, `slots[0]` is unused and `slots[1..512]` are DMX
// values 0..255. Returns the number of mapped destinations.
int frame_show_sample(const FrameShow *s, uint32_t t_ms,
                      double pct[RIG_PWM_CHANNELS], int sw[RIG_PWM_CHANNELS],
                      uint8_t slots[RIG_DMX_SLOTS + 1]);

void *frame_show_thread(void *arg);

// Bench helper: use a monotonic clock instead of the audio position.
void frame_show_monotonic_clock(FrameShow *s);

// Real outputs: PCA9685 (must be started with pwm_start()) and USB DMX.
// use_audio_clock = 1 for song playback, 0 for the bench tool.
int  frame_show_attach_hardware(FrameShow *s, const Rig *r, int use_audio_clock,
                                char *err, size_t errlen);
void frame_show_close_hardware(FrameShow *s);

#endif
