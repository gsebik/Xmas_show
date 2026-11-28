// pwmtool: standalone PCA9685 bench tool (no audio libraries needed).
//
//   pwmtool [opts] info | calibrate [N] | demo | play file.cls2 |
//                  legacy file.txt | convert IN [OUT] | set CH 0-100 |
//                  all 0-100 | off | tickcheck [N]
#include "pwm_engine.h"
#include "player.h"
#include "gpio.h"
#include "pca9685.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <getopt.h>
#include <pthread.h>
#include <time.h>

volatile sig_atomic_t stop_requested = 0;
static void on_sig(int s) { (void)s; stop_requested = 1; }

static void usage(const char *p) {
    printf("Usage: %s [options] <command>\n", p);
    printf("Commands:\n"
           "  calibrate [N]    measure I2C latency/jitter (N ticks, default 500)\n"
           "  demo             built-in breathing/wave/crossfade/strobe show\n"
           "  play FILE        play a CLS2 file (no audio)\n"
           "  legacy FILE      play a legacy TTTT BBBB.BBBB file via PWM\n"
           "  convert IN [OUT] rewrite IN as CLS2 (no hardware needed; default\n"
           "                   OUT = IN with a .cls2 extension)\n"
           "  set CH PERCENT   set one channel 0..100 (others go to 0)\n"
           "  all PERCENT      set all channels 0..100 (decimals ok, e.g. 12.5)\n"
           "  off              all channels off\n"
           "  tickcheck [N]    measure scheduled vs actual edge timing: flashes\n"
           "                   -C ch and reads back -G gpio (default 15 -> 16)\n"
           "Options:\n"
           "  -n N             number of channels from 0 (default 8)\n"
           "  -G GPIO          tickcheck feedback input (default 16, pin 36)\n"
           "  -C CH            tickcheck output channel (default 15)\n"
           "  -v               verbose\n");
    pwm_print_options();
}

// --------------------------------------------------------------
// tickcheck: flash a PCA9685 channel and timestamp the edge it produces on
// a GPIO input. Verifies the scheduling + latency compensation the show
// engine uses: write L microseconds early, the light should change exactly
// on the scheduled time.
// --------------------------------------------------------------
static int64_t now_ns(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void sleep_until_ns(int64_t t) {
    struct timespec ts = { t / 1000000000LL, t % 1000000000LL };
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
}

static inline int gpio_level(int pin, int use_mem) {
    if (!use_mem || !gpio) return 0;
    return (*(gpio + 0x34 / 4) >> pin) & 1;
}

static void gpio_input(int pin) {
    if (!gpio) return;
    volatile uint32_t *fsel = gpio + (pin / 10);
    int shift = (pin % 10) * 3;
    *fsel &= ~(7u << shift);                 // 000 = input
}

// Busy-wait for a level; returns the edge timestamp, or -1 on timeout.
static int wait_level(int pin, int level, int64_t timeout_ns, int64_t *edge) {
    int64_t end = now_ns() + timeout_ns;
    while (now_ns() < end) {
        if (gpio_level(pin, 1) == level) { *edge = now_ns(); return 0; }
    }
    return -1;
}

static int cmp64(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

static int tickcheck(int ch, int pin, int count) {
    if (!gpio) {
        fprintf(stderr, "tickcheck needs GPIO access (cap_sys_rawio or sudo)\n");
        return 1;
    }
    if (ch < 0 || ch >= PCA9685_CHANNELS) { fprintf(stderr, "bad channel\n"); return 1; }
    if (pin < 0 || pin > 27) { fprintf(stderr, "bad GPIO\n"); return 1; }

    gpio_input(pin);
    uint16_t on = 4095, off = 0;

    printf("tickcheck: PCA9685 ch%d -> GPIO %d\n", ch, pin);

    // 1) self-calibrate: how long after the write does the edge appear?
    int64_t probe[41]; int np = 0;
    for (int i = 0; i < 41; i++) {
        int64_t te;
        int64_t t0 = now_ns();
        pca9685_write(ch, 1, &on);
        if (wait_level(pin, 1, 20000000LL, &te) == 0) probe[np++] = te - t0;
        pca9685_write(ch, 1, &off);
        if (wait_level(pin, 0, 20000000LL, &te) < 0) break;
        sleep_until_ns(now_ns() + 5000000LL);
    }
    if (np < 3) {
        fprintf(stderr, "no feedback on GPIO %d: check the wire from PWM ch%d\n", pin, ch);
        return 1;
    }
    qsort(probe, np, sizeof *probe, cmp64);
    int64_t L = probe[np / 2];
    printf("edge delay after write: p50 %.0f us, min %.0f, max %.0f (n=%d)\n",
           L / 1e3, probe[0] / 1e3, probe[np - 1] / 1e3, np);

    // 2) scheduled edges: write L early, the edge should land on T.
    int64_t *err = malloc(sizeof *err * count);
    int got = 0, missed = 0;
    int64_t period = 200000000LL;            // 200 ms between ticks
    int64_t t0 = now_ns() + 100000000LL;
    for (int i = 0; i < count; i++) {
        int64_t T = t0 + i * period;
        sleep_until_ns(T - L);
        pca9685_write(ch, 1, &on);
        int64_t te;
        if (wait_level(pin, 1, 50000000LL, &te) < 0) { missed++; }
        else err[got++] = te - T;

        sleep_until_ns(T + period / 2);
        pca9685_write(ch, 1, &off);
        int64_t tf;
        if (wait_level(pin, 0, 50000000LL, &tf) < 0) missed++;
    }

    if (!got) { fprintf(stderr, "no edges measured\n"); free(err); return 1; }
    qsort(err, got, sizeof *err, cmp64);
    int64_t sum = 0, amin = err[0], amax = err[0];
    for (int i = 0; i < got; i++) {
        sum += err[i];
        if (err[i] < amin) amin = err[i];
        if (err[i] > amax) amax = err[i];
    }
    int p99i = (int)(got * 0.99); if (p99i >= got) p99i = got - 1;
    printf("scheduled edges: %d measured, %d missed\n", got, missed);
    printf("  error vs timeline: min %+.0f us, p50 %+.0f us, mean %+.0f us, p99 %+.0f us, max %+.0f us\n",
           amin / 1e3, err[got / 2] / 1e3, (double)sum / got / 1e3, err[p99i] / 1e3, amax / 1e3);
    printf("  p99-p50 spread: %.0f us\n", (err[p99i] - err[got / 2]) / 1e3);

    free(err);
    pca9685_write(ch, 1, &off);
    return missed ? 1 : 0;
}

static int run_show(Cls2Show *s) {
    printf("Playing %zu frames, %.1f s\n", s->count, s->end_ms / 1000.0);
    pwm_show_thread(s);
    return 0;
}

int main(int argc, char **argv) {
    PwmConfig c;
    pwm_config_default(&c);
    int tick_gpio = 16, tick_ch = 15;
    int opt;
    while ((opt = getopt(argc, argv, "n:G:C:vh" PWM_GETOPT)) != -1) {
        if (opt == 'n') { c.channels = atoi(optarg); continue; }
        if (opt == 'G') { tick_gpio = atoi(optarg); continue; }
        if (opt == 'C') { tick_ch = atoi(optarg); continue; }
        if (opt == 'v') { c.verbose = 1; continue; }
        if (opt == 'h') { usage(argv[0]); return 0; }
        int r = pwm_parse_opt(&c, opt, optarg ? optarg : "");
        if (r != 1) { fprintf(stderr, "bad option -%c\n", opt); usage(argv[0]); return 1; }
    }
    if (optind >= argc) { usage(argv[0]); return 1; }
    const char *cmd = argv[optind];

    // Conversion is a file operation: no chip, no realtime setup.
    if (!strcmp(cmd, "convert")) {
        if (optind + 1 >= argc) { usage(argv[0]); return 1; }
        const char *in = argv[optind + 1];
        char out[512];
        if (optind + 2 < argc) {
            snprintf(out, sizeof out, "%s", argv[optind + 2]);
        } else {
            const char *dot = strrchr(in, '.');
            size_t base = dot ? (size_t)(dot - in) : strlen(in);
            if (base + 6 >= sizeof out) { fprintf(stderr, "path too long\n"); return 1; }
            snprintf(out, sizeof out, "%.*s.cls2", (int)base, in);
            if (strcmp(out, in) == 0) {
                fprintf(stderr, "input already ends in .cls2; give an output name\n");
                return 1;
            }
        }
        Cls2Show conv;
        char cerr[200];
        int r = cls2_is_cls2_file(in) ? cls2_load(in, &conv, cerr, sizeof cerr)
                                      : cls2_load_legacy(in, &conv, cerr, sizeof cerr);
        if (r < 0) { fprintf(stderr, "%s\n", cerr); return 1; }
        if (cls2_write(out, &conv, cerr, sizeof cerr) < 0) {
            fprintf(stderr, "%s\n", cerr); cls2_free(&conv); return 1;
        }
        printf("Converted %zu frames (%d channels, %.1f s) -> %s\n",
               conv.count, conv.channels, conv.end_ms / 1000.0, out);
        cls2_free(&conv);
        return 0;
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    c.verbose = 1;                       // a bench tool: always talk
    if (pwm_start(&c) < 0) return 1;

    Cls2Show show;
    char err[200];
    int rc = 0;

    if (!strcmp(cmd, "calibrate")) {
        rc = pwm_calibrate(optind + 1 < argc ? atoi(argv[optind + 1]) : 500);
    } else if (!strcmp(cmd, "demo")) {
        if (pwm_make_demo(&show, c.channels) < 0) { fprintf(stderr, "demo failed\n"); rc = 1; }
        else { run_show(&show); cls2_free(&show); }
        pwm_all_off();
    } else if (!strcmp(cmd, "play") || !strcmp(cmd, "legacy")) {
        if (optind + 1 >= argc) { usage(argv[0]); rc = 1; }
        else {
            int r = !strcmp(cmd, "play") ? cls2_load(argv[optind + 1], &show, err, sizeof err)
                                          : cls2_load_legacy(argv[optind + 1], &show, err, sizeof err);
            if (r < 0) { fprintf(stderr, "%s\n", err); rc = 1; }
            else { run_show(&show); cls2_free(&show); }
        }
    } else if (!strcmp(cmd, "set") && optind + 2 < argc) {
        double v[16] = {0};
        int ch = atoi(argv[optind + 1]);
        if (ch < 0 || ch >= c.channels) { fprintf(stderr, "channel out of range\n"); rc = 1; }
        else { v[ch] = atof(argv[optind + 2]); rc = pwm_set_pct(v); }
    } else if (!strcmp(cmd, "all") && optind + 1 < argc) {
        rc = pwm_set_all_pct(atof(argv[optind + 1]));
    } else if (!strcmp(cmd, "tickcheck")) {
        gpio_init();
        rc = tickcheck(tick_ch, tick_gpio, optind + 1 < argc ? atoi(argv[optind + 1]) : 50);
        gpio_cleanup();
    } else if (!strcmp(cmd, "off")) {
        rc = pwm_all_off();
    } else if (!strcmp(cmd, "info")) {
        // pwm_start already printed everything
    } else { usage(argv[0]); rc = 1; }

    pwm_stop();
    return rc ? 1 : 0;
}
