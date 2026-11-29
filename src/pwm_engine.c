#define _GNU_SOURCE
#include "pwm_engine.h"
#include "pca9685.h"
#include "player.h"      // stop_requested

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>

static PwmConfig cfg;
static int started = 0;
static int auto_off = 0;
static uint16_t gamma_lut[4097];       // index: perceptual 0..4096 -> 12-bit PWM
static int64_t latency_ns = 0;         // measured I2C transaction time
static double actual_hz = 0;
static int prescale = 0;

// ------------------------------------------------------------------
// Config / options
// ------------------------------------------------------------------
void pwm_config_default(PwmConfig *c) {
    memset(c, 0, sizeof *c);
    snprintf(c->dev, sizeof c->dev, "/dev/i2c-1");
    c->addr = 0x40;
    c->freq_hz = 1000.0;
    c->gamma = 2.2;
    c->update_hz = 100;
    c->channels = 8;
    c->switches = 1u << 4;               // channel 4 = red/white relay
                                         // (0 cab, 1 strip, 2 rear panto,
                                         //  3 front panto, 4 selector,
                                         //  5 top, 6 left, 7 right)
    for (int i = 0; i < PCA9685_CHANNELS; ++i) c->trim[i] = 100;
}

int pwm_parse_opt(PwmConfig *c, int opt, const char *arg) {
    switch (opt) {
    case 'D': snprintf(c->dev, sizeof c->dev, "%s", arg); return 1;
    case 'A': c->addr = (int)strtol(arg, NULL, 0); return (c->addr > 0 && c->addr < 0x80) ? 1 : -1;
    case 'f': c->freq_hz = atof(arg); return (c->freq_hz >= 24 && c->freq_hz <= 1526) ? 1 : -1;
    case 'g': c->gamma = atof(arg); return (c->gamma >= 1.0 && c->gamma <= 4.0) ? 1 : -1;
    case 'I': c->invert = 1; return 1;
    case 'd': c->delay_ms = atof(arg); return 1;
    case 'r': c->update_hz = atoi(arg); return (c->update_hz >= 20 && c->update_hz <= 500) ? 1 : -1;
    case 'O': c->osc_hz = atof(arg); return (c->osc_hz > 1e6) ? 1 : -1;
    case 'S': {                     // -S 3 or -S 3,7 or -S none: switch channels
        c->switches = 0;
        if (strcmp(arg, "none") == 0) return 1;
        const char *p = arg;
        while (*p) {
            char *e;
            long v = strtol(p, &e, 10);
            if (e == p || v < 0 || v >= PCA9685_CHANNELS) return -1;
            c->switches |= (uint16_t)(1u << v);
            if (*e == ',') p = e + 1;
            else if (*e == '\0') break;
            else return -1;
        }
        return 1;
    }
    case 'k': {                     // -k 100,100,80,...  per-channel max %
        const char *p = arg;
        for (int i = 0; i < PCA9685_CHANNELS && *p; ++i) {
            char *e; long v = strtol(p, &e, 10);
            if (e == p || v < 0 || v > 100) return -1;
            c->trim[i] = (int)v;
            p = (*e == ',') ? e + 1 : e;
        }
        return 1;
    }
    }
    return 0;
}

void pwm_print_options(void) {
    printf("  PWM (PCA9685) options:\n");
    printf("  -D dev          I2C device (default /dev/i2c-1, \"mock\" = no hardware)\n");
    printf("  -A addr         PCA9685 address (default 0x40)\n");
    printf("  -f hz           PWM carrier frequency 24..1526 (default 1000)\n");
    printf("  -O hz           measured oscillator frequency (default 25000000)\n");
    printf("  -g gamma        perceptual gamma (default 2.2)\n");
    printf("  -I              invert outputs (LED wired to sink current)\n");
    printf("  -r hz           engine update rate 20..500 (default 100)\n");
    printf("  -d ms           shift lights later by ms (audio sync trim, may be negative)\n");
    printf("  -k p0,p1,...    per-channel max brightness in percent (default all 100)\n");
    printf("  -S list         on/off-only channels (default 4 = red/white relay;\n");
    printf("                  any non-zero target is applied as 100 %%, fades ignored)\n");
}

// ------------------------------------------------------------------
// Low level
// ------------------------------------------------------------------
static inline int64_t now_ns(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void sleep_until(int64_t abs_ns) {
    struct timespec t = { abs_ns / 1000000000LL, abs_ns % 1000000000LL };
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL);
}

static int try_realtime(int prio) {
    struct sched_param sp = { .sched_priority = prio };
    return pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0;
}

static void build_lut(double gamma) {
    for (int i = 0; i <= 4096; ++i)
        gamma_lut[i] = (uint16_t)lround(4095.0 * pow(i / 4096.0, gamma));
}

// Q perceptual (0..CLS2_Q_MAX) -> 12-bit duty with trim
static inline uint16_t q_to_pwm(uint16_t q, int trim) {
    uint32_t idx = (uint32_t)q * 4096u / CLS2_Q_MAX;
    if (idx > 4096) idx = 4096;
    uint32_t v = gamma_lut[idx];
    if (trim < 100) v = v * (uint32_t)trim / 100u;
    return (uint16_t)v;
}

static uint16_t hw_last[PCA9685_CHANNELS];
static int hw_last_valid = 0;

static int write_q(const uint16_t *q8, uint16_t *last_pwm) {
    uint16_t out[PCA9685_CHANNELS];
    int changed = 0;
    for (int c = 0; c < cfg.channels; ++c) {
        out[c] = q_to_pwm(q8[c], cfg.trim[c]);
        if (out[c] != last_pwm[c]) changed = 1;
    }
    if (!changed) return 0;
    if (pca9685_write(0, cfg.channels, out) < 0) return -1;
    memcpy(last_pwm, out, sizeof(uint16_t) * cfg.channels);
    return 0;
}

static int cmp_i64(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

// Measure how long a full-burst write takes on this bus right now.
static int64_t probe_latency(int n) {
    int64_t *d = malloc(sizeof *d * n);
    if (!d) return 0;
    uint16_t v[PCA9685_CHANNELS];
    for (int i = 0; i < n; ++i) {
        // zeros: same bytes on the wire as real data, but no visible glitch
        for (int c = 0; c < cfg.channels; ++c) v[c] = 0;
        int64_t t0 = now_ns();
        pca9685_write(0, cfg.channels, v);
        d[i] = now_ns() - t0;
        sleep_until(t0 + 2000000);       // 2 ms spacing
    }
    qsort(d, n, sizeof *d, cmp_i64);
    int64_t med = d[n / 2];
    free(d);
    return med;
}

// ------------------------------------------------------------------
// Lifecycle
// ------------------------------------------------------------------
int pwm_start(const PwmConfig *c) {
    if (started) pwm_stop();
    cfg = *c;
    if (cfg.channels < 1) cfg.channels = 1;
    if (cfg.channels > PCA9685_CHANNELS) cfg.channels = PCA9685_CHANNELS;

    if (pca9685_open(cfg.dev, cfg.addr) < 0) {
        fprintf(stderr, "PCA9685: cannot open %s @0x%02X: %s\n"
                        "  (is I2C enabled? try: ls /dev/i2c*  and  i2cdetect -y 1)\n",
                cfg.dev, cfg.addr, strerror(errno));
        return -1;
    }
    if (pca9685_configure(cfg.freq_hz, cfg.osc_hz, cfg.invert, &actual_hz, &prescale) < 0) {
        fprintf(stderr, "PCA9685: configure failed\n");
        pca9685_close();
        return -1;
    }
    build_lut(cfg.gamma);
    started = 1;
    hw_last_valid = 0;

    // Measure the real transaction time on this bus (outputs go dark: every
    // song starts from all-off anyway).
    int rt = try_realtime(80);
    latency_ns = probe_latency(50);

    if (cfg.verbose) {
        long baud = pca9685_bus_baud(cfg.dev);
        printf("PWM: %s @0x%02X, %.1f Hz (prescale %d), gamma %.2f, %d ch, bus %ld Hz\n",
               cfg.dev, cfg.addr, actual_hz, prescale, cfg.gamma, cfg.channels, baud);
        printf("PWM: I2C burst latency %.3f ms, update %d Hz, realtime %s\n",
               latency_ns / 1e6, cfg.update_hz, rt ? "yes" : "no (need cap_sys_nice)");
    }
    return 0;
}

void pwm_stop(void) {
    if (!started) return;
    pca9685_close();
    started = 0;
}

void pwm_set_auto_off(int on) { auto_off = on; }
double pwm_latency_ms(void) { return latency_ns / 1e6; }

int pwm_set_pct(const double *pct) {
    uint16_t q[CLS2_MAX_CH] = {0}, last[PCA9685_CHANNELS];
    memset(last, 0xFF, sizeof last);
    for (int c = 0; c < cfg.channels; ++c) {
        double p = pct[c] < 0 ? 0 : pct[c] > 100 ? 100 : pct[c];
        q[c] = (uint16_t)(p * 10.0 + 0.5) * CLS2_Q_PER_PERMILLE;
    }
    return write_q(q, last);
}

// Percentage-per-channel output for the frame player. Unlike pwm_set_pct()
// this keeps the last written values, so a quiet show does not spend the I2C
// bus, and it guarantees "nonzero in, nonzero out": a level above zero never
// rounds down to fully off, which would erase the low end the editor authored.
int pwm_write_pct(const double *pct, const int *is_switch, int n) {
    if (!started) return -1;
    uint16_t out[PCA9685_CHANNELS];
    int ch = cfg.channels;
    if (n < ch) ch = n;
    int changed = !hw_last_valid;
    for (int c = 0; c < ch; c++) {
        double p = pct[c];
        if (is_switch && is_switch[c]) p = p >= 50.0 ? 100.0 : 0.0;
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        uint32_t q = (uint32_t)lround(p * 10.0) * CLS2_Q_PER_PERMILLE;
        if (q > CLS2_Q_MAX) q = CLS2_Q_MAX;
        out[c] = q_to_pwm((uint16_t)q, cfg.trim[c]);
        if (p > 0 && out[c] == 0) out[c] = 1;
        if (!hw_last_valid || out[c] != hw_last[c]) changed = 1;
    }
    if (!changed) return 0;
    if (pca9685_write(0, ch, out) < 0) return -1;
    memcpy(hw_last, out, sizeof(uint16_t) * (size_t)ch);
    hw_last_valid = 1;
    return 0;
}

int pwm_set_all_pct(double pct) {
    double a[PCA9685_CHANNELS];
    for (int i = 0; i < PCA9685_CHANNELS; ++i) a[i] = pct;
    return pwm_set_pct(a);
}

int pwm_all_off(void) { return pca9685_all_off(); }

// ------------------------------------------------------------------
// Playback thread
// ------------------------------------------------------------------
void *pwm_show_thread(void *arg) {
    const Cls2Show *show = arg;
    if (!started || !show) return NULL;

    mlockall(MCL_CURRENT | MCL_FUTURE);          // best effort, avoids page faults

    const int64_t period = 1000000000LL / cfg.update_hz;
    const int64_t shift_ns = latency_ns - (int64_t)(cfg.delay_ms * 1e6);
    const int64_t end_us = (int64_t)show->end_ms * 1000;

    uint16_t q8[CLS2_MAX_CH], last_pwm[PCA9685_CHANNELS];
    memset(last_pwm, 0xFF, sizeof last_pwm);     // force first write
    size_t cursor = 0;

    int64_t max_jit = 0, max_wr = 0, sum_wr = 0, overruns = 0, ticks = 0, errs = 0;
    int64_t t0 = now_ns();

    for (int64_t k = 0;; ++k) {
        int64_t target = t0 + k * period;
        sleep_until(target);
        if (stop_requested) break;

        int64_t now = now_ns();
        int64_t jit = now - target;
        if (jit > max_jit) max_jit = jit;

        int64_t show_us = (now - t0 + shift_ns) / 1000;
        int done = show_us >= end_us;
        if (done) show_us = end_us;
        cls2_eval_masked(show, &cursor, show_us, q8, cfg.switches);

        int64_t w0 = now_ns();
        if (write_q(q8, last_pwm) < 0) errs++;
        int64_t wr = now_ns() - w0;
        if (wr > max_wr) max_wr = wr;
        sum_wr += wr;
        if (wr > period) overruns++;
        ticks++;
        if (done) break;
    }

    if (stop_requested || auto_off) pca9685_all_off();

    if (cfg.verbose && ticks) {
        printf("PWM thread:    %lld ticks, wake jitter max=%.1f us\n", (long long)ticks, max_jit / 1000.0);
        printf("I2C write:     avg=%.1f max=%.1f us, overruns=%lld, errors=%lld\n",
               sum_wr / 1000.0 / ticks, max_wr / 1000.0, (long long)overruns, (long long)errs);
    }
    return NULL;
}

// ------------------------------------------------------------------
// Calibration report
// ------------------------------------------------------------------
static void stats(const char *name, int64_t *v, int n) {
    qsort(v, n, sizeof *v, cmp_i64);
    int64_t sum = 0;
    for (int i = 0; i < n; ++i) sum += v[i];
    printf("  %-16s min %7.1f  avg %7.1f  p50 %7.1f  p99 %7.1f  max %7.1f us\n", name,
           v[0] / 1e3, sum / 1e3 / n, v[n / 2] / 1e3, v[(int)(n * 0.99)] / 1e3, v[n - 1] / 1e3);
}

int pwm_calibrate(int count) {
    if (!started) return -1;
    long baud = pca9685_bus_baud(cfg.dev);
    int bytes = pca9685_burst_bytes(cfg.channels);
    int rt = try_realtime(80);
    mlockall(MCL_CURRENT | MCL_FUTURE);

    printf("=== PCA9685 timing calibration ===\n");
    printf("Device        : %s @0x%02X\n", cfg.dev, cfg.addr);
    printf("I2C bus clock : %ld Hz%s\n", baud, baud ? "" : " (unknown)");
    printf("PWM carrier   : %.2f Hz (requested %.0f, prescale %d, osc %.0f Hz)\n",
           actual_hz, cfg.freq_hz, prescale, cfg.osc_hz > 0 ? cfg.osc_hz : PCA9685_OSC_HZ);
    printf("PWM period    : %.3f ms, 12-bit step = %.3f us\n", 1e3 / actual_hz, 1e6 / actual_hz / 4096);
    printf("Realtime      : %s\n", rt ? "SCHED_FIFO 80" : "NO (grant cap_sys_nice, or run with sudo)");
    printf("Burst         : %d channels = %d bytes on wire\n", cfg.channels, bytes);
    if (baud) {
        double theo = (bytes * 9.0 + 2) / baud * 1e6;    // 9 clocks/byte (8 + ACK) + start/stop
        printf("Theoretical   : %.1f us at %ld Hz\n", theo, baud);
    }

    int64_t *wr = malloc(sizeof *wr * count), *jit = malloc(sizeof *jit * count);
    if (!wr || !jit) return -1;
    const int64_t period = 1000000000LL / cfg.update_hz;
    uint16_t v[PCA9685_CHANNELS];
    int errs = 0;
    int64_t t0 = now_ns() + period;
    for (int i = 0; i < count; ++i) {
        int64_t target = t0 + (int64_t)i * period;
        sleep_until(target);
        jit[i] = now_ns() - target;
        for (int c = 0; c < cfg.channels; ++c) v[c] = (uint16_t)(((i + c * 400) * 13) & 0xFFF);
        int64_t w0 = now_ns();
        if (pca9685_write(0, cfg.channels, v) < 0) errs++;
        wr[i] = now_ns() - w0;
    }
    pca9685_all_off();

    printf("\nMeasured over %d ticks at %d Hz:\n", count, cfg.update_hz);
    int64_t wcopy_max, wcopy_med;
    stats("burst write", wr, count);
    wcopy_med = wr[count / 2]; wcopy_max = wr[count - 1];
    stats("wake jitter", jit, count);
    printf("  I2C errors: %d\n\n", errs);

    double duty = 100.0 * wcopy_med / period;
    printf("Result:\n");
    printf("  Output latency (compensated automatically): %.3f ms\n", wcopy_med / 1e6);
    printf("  Bus occupancy at %d Hz updates: %.1f%%\n", cfg.update_hz, duty);
    printf("  Max sustainable update rate: ~%.0f Hz (worst case %.0f Hz)\n",
           1e9 / wcopy_med, 1e9 / wcopy_max);
    if (baud && baud < 400000)
        printf("  Hint: bus is %ld Hz. Add 'dtparam=i2c_arm_baudrate=400000' (PCA9685 supports up to 1 MHz)\n"
               "        to /boot/firmware/config.txt for ~4x lower latency.\n", baud);
    if (!rt)
        printf("  Hint: without realtime priority the wake jitter above is not representative.\n");
    printf("  Flicker: carrier %.0f Hz. Fine for the eye; cameras may show banding.\n", actual_hz);
    free(wr); free(jit);
    return errs ? 1 : 0;
}

// ------------------------------------------------------------------
// Demo show
// ------------------------------------------------------------------
static Cls2Frame *add(Cls2Show *s, size_t *cap, uint32_t t, uint32_t fade) {
    if (s->count >= *cap) {
        *cap = *cap ? *cap * 2 : 256;
        s->f = realloc(s->f, *cap * sizeof *s->f);
        if (!s->f) return NULL;
    }
    Cls2Frame *f = &s->f[s->count++];
    memset(f, 0, sizeof *f);
    f->t_ms = t; f->fade_ms = fade;
    return f;
}

int pwm_make_demo(Cls2Show *s, int n) {
    memset(s, 0, sizeof *s);
    s->channels = n;
    size_t cap = 0;
    uint32_t t = 0;
    Cls2Frame *f;

    // 1) breathing, all channels together: 3 breaths of 2 s (fade up 1 s, down 1 s)
    for (int b = 0; b < 3; ++b) {
        if (!(f = add(s, &cap, t, 1000))) return -1;
        for (int c = 0; c < n; ++c) f->v[c] = 1000;
        t += 1000;
        if (!(f = add(s, &cap, t, 1000))) return -1;
        t += 1000;
    }
    // 2) traveling wave: each channel peaks in turn (4 passes), soft overlap
    for (int pass = 0; pass < 4; ++pass)
        for (int c = 0; c < n; ++c) {
            if (!(f = add(s, &cap, t, 80))) return -1;
            f->v[c] = 1000;
            if (c > 0) f->v[c - 1] = 350;
            t += 120;
        }
    if (!(f = add(s, &cap, t, 300))) return -1;
    t += 400;
    // 3) cross-fade odd <-> even, 4 times
    for (int i = 0; i < 4; ++i) {
        if (!(f = add(s, &cap, t, 500))) return -1;
        for (int c = 0; c < n; ++c) f->v[c] = (c & 1) ? 1000 : 0;
        t += 700;
        if (!(f = add(s, &cap, t, 500))) return -1;
        for (int c = 0; c < n; ++c) f->v[c] = (c & 1) ? 0 : 1000;
        t += 700;
    }
    // 4) hard strobe between 30% and 100% (instant edges, fade 0)
    for (int i = 0; i < 10; ++i) {
        if (!(f = add(s, &cap, t, 0))) return -1;
        for (int c = 0; c < n; ++c) f->v[c] = 1000;
        t += 60;
        if (!(f = add(s, &cap, t, 0))) return -1;
        for (int c = 0; c < n; ++c) f->v[c] = 300;
        t += 100;
    }
    // 5) fade out
    if (!(f = add(s, &cap, t, 1500))) return -1;
    char err[128];
    if (cls2_finalize(s, err, sizeof err) < 0) return -1;
    return 0;
}
