// pwmtool: standalone PCA9685 bench tool (no audio libraries needed).
//
//   pwmtool [opts] info | calibrate [N] | demo | play file.cls2 |
//                  legacy file.txt | convert IN [OUT] | set CH 0-100 |
//                  all 0-100 | off
#include "pwm_engine.h"
#include "player.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <getopt.h>
#include <pthread.h>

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
           "Options:\n"
           "  -n N             number of channels from 0 (default 8)\n"
           "  -v               verbose\n");
    pwm_print_options();
}

static int run_show(Cls2Show *s) {
    printf("Playing %zu frames, %.1f s\n", s->count, s->end_ms / 1000.0);
    pwm_show_thread(s);
    return 0;
}

int main(int argc, char **argv) {
    PwmConfig c;
    pwm_config_default(&c);
    int opt;
    while ((opt = getopt(argc, argv, "n:vh" PWM_GETOPT)) != -1) {
        if (opt == 'n') { c.channels = atoi(optarg); continue; }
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
    } else if (!strcmp(cmd, "off")) {
        rc = pwm_all_off();
    } else if (!strcmp(cmd, "info")) {
        // pwm_start already printed everything
    } else { usage(argv[0]); rc = 1; }

    pwm_stop();
    return rc ? 1 : 0;
}
