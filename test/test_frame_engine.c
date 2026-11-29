// Host tests for the rig patch and the frame sampler. No hardware, no audio.
//
// test/example.clsframes and test/example.fseq are produced from the golden
// project in docs/SHOW-FORMAT.md by the JS compiler (see test/test_frames.c).
#include "clsframes.h"
#include "rig.h"
#include "frame_engine.h"
#include "json.h"
#include "dmx.h"
#include "audio_clock.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (!f) { printf("cannot write %s\n", path); exit(2); }
    fputs(text, f);
    fclose(f);
}

static const char *DMX_RIG =
    "{"
    "  \"format\":\"cls-rig\",\"version\":1,"
    "  \"pwm\":{\"device\":\"mock\",\"channels\":8},"
    "  \"dmx\":{\"device\":\"mock\",\"universe\":1},"
    "  \"map\":["
    "    {\"scalar\":\"cab.level\",\"pwm\":0},"
    "    {\"scalar\":\"strip.level\",\"pwm\":1},"
    "    {\"scalar\":\"rw.state\",\"pwm\":4,\"switch\":true},"
    "    {\"scalar\":\"front.level\",\"dmx\":10},"
    "    {\"scalar\":\"front.color.r\",\"dmx\":11},"
    "    {\"scalar\":\"front.color.g\",\"dmx\":12},"
    "    {\"scalar\":\"front.color.b\",\"dmx\":13}"
    "  ]"
    "}";

static int pwm_ticks = 0;
static int dmx_sends = 0;
static void count_pwm(void *ctx, const double pct[], const int sw[], int n) {
    (void)ctx; (void)pct; (void)sw; (void)n;
    pwm_ticks++;
}
static int slow_dmx(void *ctx, const uint8_t slots[]) {
    (void)ctx; (void)slots;
    dmx_sends++;
    usleep(50000);              // deliberately slower than a DMX frame
    return 0;
}

int main(void) {
    // ---------------------------------------------------------------- JSON
    {
        char err[120];
        JsonValue *v = json_parse("{\"a\":[1,2,{\"b\":\"x\\n\"}],\"c\":true,\"d\":2.5}", err, sizeof err);
        CHECK(v != NULL);
        if (v) {
            JsonValue *a = json_get(v, "a");
            CHECK(a && a->type == JSON_ARRAY && a->count == 3);
            CHECK(a && a->items[2] && !strcmp(json_get_string(a->items[2], "b"), "x\n"));
            CHECK(json_get_bool(v, "c", 0) == 1);
            CHECK(json_get_number(v, "d", 0) == 2.5);
            CHECK(json_get(v, "missing") == NULL);
            json_free(v);
        }
        CHECK(json_parse("{\"a\":", err, sizeof err) == NULL);
        CHECK(json_parse("[1,2] trailing", err, sizeof err) == NULL);
        CHECK(json_parse("{\"a\" 1}", err, sizeof err) == NULL);
    }

    // ---------------------------------------------------------------- default rig
    Rig rig;
    ClsFrames f;
    char err[200];
    CHECK(clsframes_load("test/example.clsframes", &f, err, sizeof err) == 0);
    rig_default_train(&rig);
    CHECK(rig.count == 8);
    CHECK(rig.map[4].is_switch == 1);
    CHECK(strcmp(rig.map[0].key, "cab.level") == 0);

    FrameShow show;
    FrameConfig cfg;
    frame_config_default(&cfg);
    CHECK(frame_show_prepare(&show, &f, &rig, &cfg, err, sizeof err) == 0);

    double pct[RIG_PWM_CHANNELS];
    int sw[RIG_PWM_CHANNELS];
    uint8_t slots[RIG_DMX_SLOTS + 1];
    CHECK(frame_show_sample(&show, 500, pct, sw, slots) > 0);
    CHECK(pct[0] > 19.9 && pct[0] < 20.1);        // cab 20 %
    CHECK(pct[1] > 24.9 && pct[1] < 25.1);        // strip 25 %
    CHECK(sw[4] == 1);                             // selector is a switch
    CHECK(pct[4] == 0.0);                          // off before 1000 ms
    CHECK(show.bound.dmx_used == 0);               // train rig has no DMX

    frame_show_sample(&show, 1000, pct, sw, slots);
    CHECK(pct[0] > 79.9 && pct[0] < 80.1);
    CHECK(pct[1] > 49.9 && pct[1] < 50.1);
    CHECK(pct[4] == 100.0);                        // hard on at 1000 ms

    // selectors never pass through an intermediate duty cycle
    int snapped = 1;
    for (uint32_t t = 900; t <= 1100; t += 5) {
        frame_show_sample(&show, t, pct, sw, slots);
        if (pct[4] != 0.0 && pct[4] != 100.0) snapped = 0;
    }
    CHECK(snapped);

    // past the end clamps to the last frame, it does not read out of bounds
    frame_show_sample(&show, 999999, pct, sw, slots);
    CHECK(pct[0] > 79.9 && pct[0] < 80.1);
    clsframes_free(&f);

    // ---------------------------------------------------------------- DMX rig
    write_text("/tmp/_cls_dmx.rig.json", DMX_RIG);
    CHECK(rig_load("/tmp/_cls_dmx.rig.json", &rig, err, sizeof err) == 0);
    CHECK(rig.count == 7);
    CHECK(rig.dmx_dev[0] != 0);

    CHECK(clsframes_load("test/example.fseq", &f, err, sizeof err) == 0);
    CHECK(frame_show_prepare(&show, &f, &rig, &cfg, err, sizeof err) == 0);
    CHECK(show.bound.dmx_used == 13);

    frame_show_sample(&show, 500, pct, sw, slots);
    CHECK(pct[0] > 19.9 && pct[0] < 20.1);        // FSEQ 51/255 -> 20 %
    CHECK(pct[1] > 24.9 && pct[1] < 25.1);
    CHECK(slots[10] == 255);                       // front.level 100 %
    CHECK(slots[11] == 255);                       // red
    CHECK(slots[12] == 51);                        // halfway from red to gold
    CHECK(slots[13] == 0);
    CHECK(slots[0] == 0);                          // slot 0 unused

    frame_show_sample(&show, 1000, pct, sw, slots);
    CHECK(slots[12] == 102);                       // #FF6600
    CHECK(pct[4] == 100.0);                        // selector still PWM ch 4
    clsframes_free(&f);

    // ---------------------------------------------------------------- bad rigs
    write_text("/tmp/_cls_dup.rig.json",
        "{\"format\":\"cls-rig\",\"version\":1,\"map\":["
        "{\"scalar\":\"cab.level\",\"pwm\":0},{\"scalar\":\"strip.level\",\"pwm\":0}]}");
    CHECK(rig_load("/tmp/_cls_dup.rig.json", &rig, err, sizeof err) == 0);  // parse ok
    CHECK(clsframes_load("test/example.clsframes", &f, err, sizeof err) == 0);
    CHECK(rig_bind(&rig, &f, &show.bound, err, sizeof err) < 0);             // but bind fails
    clsframes_free(&f);

    write_text("/tmp/_cls_missing.rig.json",
        "{\"format\":\"cls-rig\",\"version\":1,\"map\":["
        "{\"scalar\":\"no.such.channel\",\"pwm\":0}]}");
    CHECK(rig_load("/tmp/_cls_missing.rig.json", &rig, err, sizeof err) == 0);
    CHECK(clsframes_load("test/example.clsframes", &f, err, sizeof err) == 0);
    CHECK(rig_bind(&rig, &f, &show.bound, err, sizeof err) < 0);
    clsframes_free(&f);

    write_text("/tmp/_cls_optional.rig.json",
        "{\"format\":\"cls-rig\",\"version\":1,\"map\":["
        "{\"scalar\":\"no.such.channel\",\"pwm\":0,\"optional\":true},"
        "{\"scalar\":\"cab.level\",\"pwm\":0}]}");
    CHECK(rig_load("/tmp/_cls_optional.rig.json", &rig, err, sizeof err) == 0);
    CHECK(clsframes_load("test/example.clsframes", &f, err, sizeof err) == 0);
    CHECK(rig_bind(&rig, &f, &show.bound, err, sizeof err) == 0);
    CHECK(show.bound.pwm_index[0] == 0);
    clsframes_free(&f);

    write_text("/tmp/_cls_range.rig.json",
        "{\"format\":\"cls-rig\",\"version\":1,\"map\":["
        "{\"scalar\":\"cab.level\",\"dmx\":999}]}");
    CHECK(rig_load("/tmp/_cls_range.rig.json", &rig, err, sizeof err) < 0);

    // ---------------------------------------------------------------- rig by index (raw FSEQ)
    write_text("/tmp/_cls_index.rig.json",
        "{\"format\":\"cls-rig\",\"version\":1,\"map\":["
        "{\"channel\":1,\"pwm\":0}]}");
    CHECK(rig_load("/tmp/_cls_index.rig.json", &rig, err, sizeof err) == 0);
    CHECK(clsframes_load("test/example.fseq", &f, err, sizeof err) == 0);
    CHECK(rig_bind(&rig, &f, &show.bound, err, sizeof err) == 0);
    CHECK(show.bound.pwm_index[0] == 1);
    frame_show_sample(&show, 500, pct, sw, slots);
    CHECK(pct[0] > 24.9 && pct[0] < 25.1);        // channel 1 is the strip
    clsframes_free(&f);

    // ---------------------------------------------------------------- nothing mapped
    {
        write_text("/tmp/_cls_none.rig.json",
            "{\"format\":\"cls-rig\",\"version\":1,\"map\":["
            "{\"scalar\":\"no.such.channel\",\"pwm\":0,\"optional\":true}]}");
        Rig none;
        CHECK(rig_load("/tmp/_cls_none.rig.json", &none, err, sizeof err) == 0);
        CHECK(clsframes_load("test/example.clsframes", &f, err, sizeof err) == 0);
        CHECK(frame_show_prepare(&show, &f, &none, &cfg, err, sizeof err) < 0);
        clsframes_free(&f);
    }

    // ---------------------------------------------------------------- DMX mock
    {
        DmxOut *d = dmx_open("mock", err, sizeof err);
        CHECK(d != NULL);
        uint8_t out[512];
        memset(out, 0, sizeof out);
        out[0] = 10;
        out[1] = 20;
        out[2] = 255;
        CHECK(dmx_send(d, 1, out, 3) == 0);
        memset(out, 0, sizeof out);
        CHECK(dmx_last(d, out, 512) == 3);
        CHECK(out[0] == 10 && out[1] == 20 && out[2] == 255);
        CHECK(dmx_send(d, 2, out, 3) < 0);          // single universe only
        dmx_close(d);
        CHECK(dmx_open("/dev/definitely-not-a-dmx-port", err, sizeof err) == NULL);
    }

    // ---------------------------------------------------------------- audio clock
    {
        audio_clock_reset();
        CHECK(audio_playback_ms() < 0);
        audio_clock_update(44100, 0, 44100);
        double ms = audio_playback_ms();
        CHECK(ms >= 1000.0 && ms < 1200.0);
        audio_clock_reset();
        CHECK(audio_playback_ms() < 0);
    }

    // ---------------------------------------------------------------- DMX does not stall PWM
    {
        CHECK(clsframes_load("test/example.clsframes", &f, err, sizeof err) == 0);
        f.frame_count = 30;                     // 300 ms of show
        f.duration_ms = 300;
        FrameConfig cfg2;
        frame_config_default(&cfg2);
        cfg2.refresh_hz = 100;
        cfg2.dmx_hz = 20;
        CHECK(frame_show_prepare(&show, &f, &rig, &cfg2, err, sizeof err) == 0);
        show.pwm_out = count_pwm;
        show.dmx_out = slow_dmx;
        frame_show_monotonic_clock(&show);
        pwm_ticks = 0;
        dmx_sends = 0;
        frame_show_thread(&show);
        CHECK(pwm_ticks >= 20);                 // inline DMX would give ~5
        CHECK(dmx_sends >= 1);
        clsframes_free(&f);
    }

    printf(fails ? "\n%d FAILED\n" : "\nframe engine tests passed\n", fails);
    return fails ? 1 : 0;
}
