// Host tests for the CLSF frame reader. No hardware, no audio.
//
// test/example.clsframes is produced from the golden project in
// docs/SHOW-FORMAT.md by the web/CLI compiler:
//
//   node tools/show-project.js example song.show.json
//   node tools/show-project.js frames  song.show.json example.clsframes
//
// in ~/src/cls-simulator. If the protocol or the example changes, regenerate
// it and update the expected values here.
#include "clsframes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

#define FRAME_MS 10
#define CHANNELS 7
#define CAB 0
#define STRIP 1
#define RW 2
#define FRONT_LEVEL 3
#define FRONT_R 4
#define FRONT_G 5
#define FRONT_B 6

static void write_file(const char *p, const void *data, size_t n) {
    FILE *f = fopen(p, "wb");
    fwrite(data, 1, n, f);
    fclose(f);
}

static void make_broken(void) {
    unsigned char good[64];
    for (int i = 0; i < 64; i++) good[i] = (unsigned char)i;
    memcpy(good, "CLSF", 4);

    // wrong magic
    unsigned char bad[64];
    memcpy(bad, good, 64);
    bad[0] = 'X';
    write_file("/tmp/_clsf_badmagic.bin", bad, sizeof bad);

    // truncated payload: valid header saying 10 frames x 4 channels but no data
    const char *manifest = "{\"format\":\"cls-frames\",\"frameStepMs\":10,"
        "\"durationMs\":100,\"frameCount\":10,\"channelCount\":4}";
    unsigned hlen = (unsigned)strlen(manifest);
    unsigned char hdr[10 + 256];
    memcpy(hdr, "CLSF", 4);
    hdr[4] = 1; hdr[5] = 0;
    hdr[6] = (unsigned char)(hlen & 0xFF);
    hdr[7] = (unsigned char)((hlen >> 8) & 0xFF);
    hdr[8] = 0; hdr[9] = 0;
    memcpy(hdr + 10, manifest, hlen);
    write_file("/tmp/_clsf_truncated.bin", hdr, 10 + hlen);

    // zero frame interval
    const char *zero = "{\"format\":\"cls-frames\",\"frameStepMs\":0,"
        "\"durationMs\":100,\"frameCount\":10,\"channelCount\":4}";
    unsigned zlen = (unsigned)strlen(zero);
    memcpy(hdr, "CLSF", 4);
    hdr[6] = (unsigned char)(zlen & 0xFF);
    hdr[7] = (unsigned char)((zlen >> 8) & 0xFF);
    memcpy(hdr + 10, zero, zlen);
    write_file("/tmp/_clsf_zerostep.bin", hdr, 10 + zlen);
}

int main(void) {
    char err[200];
    ClsFrames f;

    CHECK(clsframes_load("test/example.clsframes", &f, err, sizeof err) == 0);
    CHECK(f.frame_step_ms == FRAME_MS);
    CHECK(f.duration_ms == 2000);
    CHECK(f.frame_count == 200);
    CHECK(f.channels == CHANNELS);

    // golden values from docs/SHOW-FORMAT.md section 7
    CHECK(clsframes_value(&f, 0, CAB) == 0);
    CHECK(clsframes_value(&f, 500, CAB) == 13107);          // 20 %
    CHECK(clsframes_value(&f, 500, STRIP) == 16384);        // 25 %
    CHECK(clsframes_value(&f, 500, RW) == 0);
    CHECK(clsframes_value(&f, 500, FRONT_LEVEL) == 65535);
    CHECK(clsframes_value(&f, 500, FRONT_R) == 65535);
    CHECK(clsframes_value(&f, 500, FRONT_G) == 13107);      // 51 / 255
    CHECK(clsframes_value(&f, 500, FRONT_B) == 0);

    CHECK(clsframes_value(&f, 1000, CAB) == 52428);         // 80 %
    CHECK(clsframes_value(&f, 1000, STRIP) == 32768);       // 50 %
    CHECK(clsframes_value(&f, 1000, RW) == 65535);          // relay snaps on

    // exact frame boundaries between 500 and 510
    CHECK(clsframes_value(&f, 509, CAB) == 13107);
    CHECK(clsframes_value(&f, 510, CAB) == 13637);          // inQuad(0.51) * 80 %

    // a seek to 500 must equal sampling it on the way through
    uint16_t before = clsframes_value(&f, 500, STRIP);
    clsframes_value(&f, 1900, STRIP);
    clsframes_value(&f, 0, STRIP);
    CHECK(clsframes_value(&f, 500, STRIP) == before);

    // clamp at both ends, and no invented frame past the duration
    CHECK(clsframes_value(&f, 900000, CAB) == clsframes_value(&f, 1990, CAB));
    CHECK(clsframes_value(&f, 0, CAB) == 0);
    CHECK(clsframes_value(&f, 1995, STRIP) == clsframes_value(&f, 1990, STRIP));

    // invalid channel returns 0 rather than reading out of bounds
    CHECK(clsframes_value(&f, 500, CHANNELS) == 0);
    CHECK(clsframes_value(&f, 500, -1) == 0);

    CHECK(f.manifest && strstr(f.manifest, "cab.level") != NULL);
    CHECK(clsframes_channel_for(&f, "cab.level") == CAB);
    CHECK(clsframes_channel_for(&f, "front.color.g") == FRONT_G);
    CHECK(clsframes_channel_for(&f, "no.such") == -1);
    clsframes_free(&f);

    // The same show exported as FSEQ: 8-bit channels, padded to one universe.
    CHECK(clsframes_load("test/example.fseq", &f, err, sizeof err) == 0);
    CHECK(f.source == CLSF_SOURCE_FSEQ);
    CHECK(f.frame_step_ms == FRAME_MS);
    CHECK(f.frame_count == 200);
    CHECK(f.channels == 512);
    CHECK(f.duration_ms == 2000);
    CHECK(f.key_count == 7);
    CHECK(clsframes_channel_for(&f, "cab.level") == CAB);
    CHECK(clsframes_channel_for(&f, "front.color.g") == FRONT_G);
    // 51/255 of full scale in 8-bit becomes 51*257 in the 16-bit view
    CHECK(clsframes_value(&f, 500, CAB) == 51 * 257);
    CHECK(clsframes_value(&f, 500, STRIP) == 64 * 257);
    CHECK(clsframes_value(&f, 500, RW) == 0);
    CHECK(clsframes_value(&f, 1000, RW) == 65535);
    CHECK(clsframes_value(&f, 500, FRONT_G) == 51 * 257);
    clsframes_free(&f);

    CHECK(frames_is_frame_file("test/example.clsframes") == 1);
    CHECK(frames_is_frame_file("test/example.fseq") == 1);
    CHECK(frames_is_frame_file("Makefile") == 0);

    // error paths
    make_broken();
    CHECK(clsframes_load("/tmp/_clsf_badmagic.bin", &f, err, sizeof err) == -1);
    CHECK(clsframes_load("/tmp/_clsf_truncated.bin", &f, err, sizeof err) == -1);
    CHECK(clsframes_load("/tmp/_clsf_zerostep.bin", &f, err, sizeof err) == -1);
    CHECK(clsframes_load("/tmp/definitely-not-here.clsframes", &f, err, sizeof err) == -1);

    printf(fails ? "\n%d FAILED\n" : "\nframe tests passed\n", fails);
    return fails ? 1 : 0;
}
