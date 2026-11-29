// Host-side tests for the CLS2 parser/interpolator and the PWM engine in
// mock mode (no hardware). Run: make test
#include "cls2.h"
#include "legacy_pattern.h"
#include "load.h"
#include "pwm_engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <assert.h>

volatile sig_atomic_t stop_requested = 0;
static int fails = 0;
#define PCT(p) ((int)((p) * 640))   /* percent -> Q units */
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void write_file(const char *p, const char *txt) { FILE *f = fopen(p, "w"); fputs(txt, f); fclose(f); }
static int near(int a, int b, int tol) { return abs(a - b) <= tol; }

int main(void) {
    char err[200];
    Cls2Show s;
    const char *tmp = "/tmp/_cls2_test.cls2";

    // --- basic fade + hold
    write_file(tmp, "CLS2 2\n# comment\n0 0 0 0\n1000 500 80 40.5   # trailing\n2000 0 0 100\n");
    CHECK(cls2_load(tmp, &s, err, sizeof err) == 0);
    CHECK(s.channels == 2 && s.count == 3 && s.end_ms == 2000);
    uint16_t q[CLS2_MAX_CH]; size_t cur = 0;
    cls2_eval(&s, &cur, 0, q);        CHECK(q[0] == 0);
    cls2_eval(&s, &cur, 1000000, q);  CHECK(q[0] == 0);                 // fade just starting
    cls2_eval(&s, &cur, 1250000, q);  CHECK(near(q[0], PCT(40), 2) && near(q[1], PCT(20.25), 2)); // halfway
    cls2_eval(&s, &cur, 1500000, q);  CHECK(q[0] == PCT(80) && q[1] == PCT(40.5));
    cls2_eval(&s, &cur, 1900000, q);  CHECK(q[0] == PCT(80));         // held
    cls2_eval(&s, &cur, 2000000, q);  CHECK(q[0] == 0 && q[1] == CLS2_Q_MAX); // fade 0 = instant
    cls2_eval(&s, &cur, 1250000, q);  CHECK(near(q[0], PCT(40), 2));  // backwards seek
    cls2_free(&s);

    // --- new command during a running fade starts from the CURRENT value
    write_file(tmp, "CLS2 1\n0 1000 80\n500 500 0\n");
    CHECK(cls2_load(tmp, &s, err, sizeof err) == 0);
    cur = 0;
    cls2_eval(&s, &cur, 500000, q);   CHECK(near(q[0], PCT(40), 2));  // 50% up
    cls2_eval(&s, &cur, 750000, q);   CHECK(near(q[0], PCT(20), 2));   // halfway 40 -> 0
    cls2_eval(&s, &cur, 1000000, q);  CHECK(q[0] == 0);
    CHECK(s.end_ms == 1000);
    cls2_free(&s);

    // --- channels move independently: the worked example from docs/PWM.md.
    // One lamp holds, one swells, one flashes in the middle; the flash rows
    // carry the swell's in-progress value so it is not interrupted.
    write_file(tmp,
        "CLS2 8\n"
        "0 0 40 0 0 0 0 0 0 0\n"
        "0 2000 40 100 0 0 0 0 0 0\n"
        "1000 0 40 50 0 0 0 100 0 0\n"
        "1000 1000 40 100 0 0 0 100 0 0\n"
        "1100 0 40 55 0 0 0 0 0 0\n"
        "1100 900 40 100 0 0 0 0 0 0\n");
    CHECK(cls2_load(tmp, &s, err, sizeof err) == 0);
    CHECK(s.count == 6 && s.end_ms == 2000);
    cur = 0;
    cls2_eval(&s, &cur, 0, q);
    CHECK(q[0] == PCT(40) && q[1] == 0 && q[5] == 0);
    cls2_eval(&s, &cur, 500000, q);
    CHECK(near(q[1], PCT(25), 2) && q[5] == 0);            // swell halfway
    cls2_eval(&s, &cur, 1000000, q);
    CHECK(near(q[1], PCT(50), 2) && q[5] == CLS2_Q_MAX);   // flash peak
    cls2_eval(&s, &cur, 1050000, q);
    CHECK(near(q[1], PCT(52.5), 2) && q[5] == CLS2_Q_MAX); // swell carried on
    cls2_eval(&s, &cur, 1100000, q);
    CHECK(near(q[1], PCT(55), 2) && q[5] == 0);            // flash off
    cls2_eval(&s, &cur, 1500000, q);
    CHECK(near(q[1], PCT(75), 2));                          // swell continues
    cls2_eval(&s, &cur, 2000000, q);
    CHECK(q[1] == PCT(100) && q[0] == PCT(40));
    cls2_free(&s);

    // --- legacy conversion (leftmost bit = channel 0, 10 ms rounding)
    write_file(tmp, "0100 1000.0001\n0053 0000.0000\n");
    CHECK(cls2_load_legacy(tmp, &s, err, sizeof err) == 0);
    CHECK(s.count == 2 && s.f[0].v[0] == 1000 && s.f[0].v[7] == 1000 && s.f[0].v[3] == 0);
    CHECK(s.f[1].t_ms == 100 && s.end_ms == 150);
    cls2_free(&s);

    // --- legacy parser: three time forms, bit order, comments
    {
        LegacyRecord r;
        CHECK(legacy_parse_line("0400 0000.0001", &r) == 1 && !r.has_time && r.duration_ms == 400 && r.bits == 0x01);
        CHECK(legacy_parse_line("0000.1000", &r) == 0);
        CHECK(legacy_parse_line("  @00:00.405 0000.0111\n", &r) == 1 && r.has_time && r.time_ms == 405 && r.bits == 0x07);
        CHECK(legacy_parse_line("@01:02.5 1000.0000", &r) == 1 && r.time_ms == 62500 && r.bits == 0x80);
        CHECK(legacy_parse_line("@1234 00000001", &r) == 1 && r.time_ms == 1234 && r.bits == 0x01);
        CHECK(legacy_parse_line("@00:00.405 0000.0111 # trail", &r) == 1 && r.bits == 0x07);
        CHECK(legacy_parse_line("", &r) == 0);
        CHECK(legacy_parse_line("# comment", &r) == 0);
        CHECK(legacy_parse_line("0400 0001", &r) == 1 && r.bits == 0x10);  // short bit string padded right
        CHECK(legacy_parse_line("@bad 0000.0000", &r) == 0);
        CHECK(legacy_parse_line("@00:61.000 0000.0000", &r) == 0);
        CHECK(legacy_parse_line("0400 0000.00001", &r) == 0);
        uint32_t ms;
        CHECK(legacy_parse_time("2:03.004", &ms) == 0 && ms == 123004);
        CHECK(legacy_parse_time("9999", &ms) == 0 && ms == 9999);
        CHECK(legacy_parse_time("1:2.3", &ms) == 0 && ms == 62300);
        CHECK(legacy_parse_time("0:0", &ms) == 0 && ms == 0);
    }

    // --- legacy conversion of absolute @times (simulator default output)
    write_file(tmp, "@00:00.405 0000.0111\n@00:00.485 0000.0000\n@00:01.000 1000.0000\n");
    CHECK(cls2_load_legacy(tmp, &s, err, sizeof err) == 0);
    CHECK(s.count == 3);
    CHECK(s.f[0].t_ms == 405 && s.f[0].v[5] == 1000 && s.f[0].v[6] == 1000 && s.f[0].v[7] == 1000);
    CHECK(s.f[1].t_ms == 485 && s.f[1].v[4] == 0 && s.f[1].v[7] == 0);
    CHECK(s.f[2].t_ms == 1000 && s.f[2].v[0] == 1000 && s.f[0].fade_ms == 0);
    cur = 0;
    cls2_eval(&s, &cur, 400000, q);   CHECK(q[5] == 0);                  // still dark
    cls2_eval(&s, &cur, 405000, q);   CHECK(q[5] == CLS2_Q_MAX);         // instant on
    cls2_eval(&s, &cur, 480000, q);   CHECK(q[5] == CLS2_Q_MAX);
    cls2_eval(&s, &cur, 485000, q);   CHECK(q[5] == 0);
    cls2_eval(&s, &cur, 1000000, q);  CHECK(q[0] == CLS2_Q_MAX && q[5] == 0);
    CHECK(s.end_ms == 1000);
    cls2_free(&s);

    // --- same file through the GPIO pattern loader: absolute times become
    //     hold durations, starting with "all off" from t=0
    write_file(tmp, "@00:00.405 0000.0111\n@00:00.485 0000.0000\n@00:01.000 1000.0000\n");
    load_patterns(tmp);
    CHECK(pattern_count == 4);
    CHECK(patterns[0].duration_ms == 410 && patterns[0].pattern == 0x00);   // 405 rounded to 410
    CHECK(patterns[1].duration_ms == 80  && patterns[1].pattern == 0x07);
    CHECK(patterns[2].duration_ms == 520 && patterns[2].pattern == 0x00);   // 485 -> 1000
    CHECK(patterns[3].duration_ms == 10  && patterns[3].pattern == 0x80);   // last row applied

    // --- switch channels: channel 3 snaps to 0/100 and ignores fades
    write_file(tmp, "CLS2 4\n0 0 0 0 0 0\n1000 500 0 0 0 100\n2000 500 0 0 0 0\n");
    CHECK(cls2_load(tmp, &s, err, sizeof err) == 0);
    cur = 0;
    cls2_eval_masked(&s, &cur, 999000, q, 1u << 3);    CHECK(q[3] == 0);
    cls2_eval_masked(&s, &cur, 1000000, q, 1u << 3);   CHECK(q[3] == CLS2_Q_MAX); // instant on
    cls2_eval_masked(&s, &cur, 1200000, q, 1u << 3);   CHECK(q[3] == CLS2_Q_MAX); // held through fade
    cur = 0;
    cls2_eval(&s, &cur, 1200000, q);                   CHECK(q[3] > 0 && q[3] < CLS2_Q_MAX); // smooth without mask
    cls2_eval_masked(&s, &cur, 2000000, q, 1u << 3);   CHECK(q[3] == 0);           // instant off
    cls2_free(&s);

    // --- writer: CLS2 in, CLS2 out, same show
    write_file(tmp, "CLS2 2\n0 0 0 0\n1000 500 80 40.5\n3000 0 0 0\n");
    CHECK(cls2_load(tmp, &s, err, sizeof err) == 0);
    const char *outp = "/tmp/_cls2_write_test.cls2";
    CHECK(cls2_write(outp, &s, err, sizeof err) == 0);
    Cls2Show written;
    CHECK(cls2_load(outp, &written, err, sizeof err) == 0);
    CHECK(written.channels == 2 && written.count == 3 && written.end_ms == s.end_ms);
    size_t cw = 0, cs = 0;
    uint16_t qw[CLS2_MAX_CH], qs[CLS2_MAX_CH];
    cls2_eval(&written, &cw, 1250000, qw);
    cls2_eval(&s, &cs, 1250000, qs);
    CHECK(qw[0] == qs[0] && qw[1] == qs[1]);
    cls2_free(&written);
    cls2_free(&s);
    remove(outp);

    // --- format detection by content (not by file name)
    write_file(tmp, "CLS2 2\n0 0 0 0\n");
    CHECK(cls2_is_cls2_file(tmp) == 1);
    write_file(tmp, "# comment\n\n0400 0000.0001\n");
    CHECK(cls2_is_cls2_file(tmp) == 0);
    write_file(tmp, "\n# x\nCLS2 8\n");
    CHECK(cls2_is_cls2_file(tmp) == 1);
    CHECK(cls2_is_cls2_file("/nonexistent") == 0);

    // --- error handling
    write_file(tmp, "CLS2 2\n0 0 1\n");                 CHECK(cls2_load(tmp, &s, err, sizeof err) < 0);
    write_file(tmp, "CLS2 2\n0 0 1 101\n");              CHECK(cls2_load(tmp, &s, err, sizeof err) < 0);
    write_file(tmp, "CLS2 2\n100 0 1 1\n50 0 1 1\n");    CHECK(cls2_load(tmp, &s, err, sizeof err) < 0);
    write_file(tmp, "0 0 1 1\n");                        CHECK(cls2_load(tmp, &s, err, sizeof err) < 0);
    write_file(tmp, "CLS2 2\n0 0 1 1 1\n");              CHECK(cls2_load(tmp, &s, err, sizeof err) < 0);
    write_file(tmp, "CLS2 17\n");                        CHECK(cls2_load(tmp, &s, err, sizeof err) < 0);
    write_file(tmp, "CLS2 2\n0 0 -5 1\n");               CHECK(cls2_load(tmp, &s, err, sizeof err) < 0);
    CHECK(cls2_load("/nonexistent", &s, err, sizeof err) < 0);

    // --- switch defaults follow the rig map: channel 4 is the R/W relay
    {
        PwmConfig d; pwm_config_default(&d);
        CHECK(d.switches == (1u << 4));
    }

    // --- engine in mock mode: demo runs and ends by itself
    PwmConfig c; pwm_config_default(&c);
    snprintf(c.dev, sizeof c.dev, "mock");
    c.update_hz = 500;
    CHECK(pwm_start(&c) == 0);
    Cls2Show d;
    CHECK(pwm_make_demo(&d, 8) == 0);
    CHECK(d.count > 50 && d.end_ms > 10000);
    cls2_free(&d);
    write_file(tmp, "CLS2 8\n0 0 100 100 100 100 100 100 100 100\n200 0 0 0 0 0 0 0 0 0\n");
    CHECK(cls2_load(tmp, &d, err, sizeof err) == 0);
    pwm_show_thread(&d);                                 // ~0.2 s
    cls2_free(&d);
    CHECK(pwm_calibrate(50) == 0);
    pwm_stop();

    remove(tmp);
    printf(fails ? "\n%d FAILED\n" : "\nall tests passed\n", fails);
    return fails ? 1 : 0;
}
