#ifndef PWM_ENGINE_H
#define PWM_ENGINE_H

#include <stdint.h>
#include "cls2.h"
#include "pca9685.h"

// Real-time PWM playback engine on top of the PCA9685.
//
// Pipeline per tick (default 100 Hz, SCHED_FIFO):
//   show time -> CLS2 interpolation (perceptual, Q) -> gamma LUT ->
//   per-channel trim -> 12-bit PWM -> ONE burst I2C write (only if changed)
//
// Latency handling: a value computed at wake time t lands on the chip about
// one I2C transaction later. pwm_start() measures that transaction time on
// the real bus and the engine evaluates the show at (t + latency) so what
// the chip shows is what the timeline says. `delay_ms` is a manual trim
// (positive = lights later, e.g. to line up with ALSA output latency).

typedef struct {
    char    dev[64];       // /dev/i2c-1, or "mock"
    int     addr;          // 0x40 default
    double  freq_hz;       // PWM carrier, 24..1526 (default 1000)
    double  osc_hz;        // measured oscillator, 0 = nominal 25 MHz
    double  gamma;         // perceptual curve exponent (default 2.2)
    int     invert;        // output polarity (sinking LED wiring)
    int     update_hz;     // engine tick rate (default 100)
    double  delay_ms;      // manual sync trim
    int     channels;      // channels driven, from channel 0 (default 8)
    int     trim[PCA9685_CHANNELS];  // per-channel max brightness %, default 100
    uint16_t switches;     // mask: channels that are on/off only (default ch3)
    int     verbose;
} PwmConfig;

void pwm_config_default(PwmConfig *c);

// getopt string for the options below, and a handler. Returns 1 if `opt`
// was a PWM option (applied to c), 0 if not, -1 on bad argument.
#define PWM_GETOPT "D:A:f:g:Id:r:O:k:S:"
int  pwm_parse_opt(PwmConfig *c, int opt, const char *arg);
void pwm_print_options(void);

// Open + configure the chip, build gamma LUT, measure I2C latency.
int  pwm_start(const PwmConfig *c);
void pwm_stop(void);

// Immediately set all configured channels to the same / individual percent (0..100).
int  pwm_set_all_pct(double pct);
int  pwm_set_pct(const double *pct);   // one value per configured channel
// Frame-player output: percentages plus optional hard-switch flags, writing
// only when something changed. A nonzero level is never mapped to fully off.
int  pwm_write_pct(const double *pct, const int *is_switch, int n);
int  pwm_all_off(void);

// Playback thread body: arg = const Cls2Show*. Runs until the show ends or
// stop_requested. Leaves final state latched unless stop was requested or
// pwm_set_auto_off(1).
void *pwm_show_thread(void *arg);
void  pwm_set_auto_off(int on);

// Run the timing characterization (prints a report). count = samples.
int  pwm_calibrate(int count);

// Built-in test show (breathing, chase, cross-fade, strobe). Caller frees.
int  pwm_make_demo(Cls2Show *out, int channels);

double pwm_latency_ms(void);

#endif
