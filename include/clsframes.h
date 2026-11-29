#ifndef CLSFRAMES_H
#define CLSFRAMES_H

#include <stdint.h>
#include <stddef.h>

// Compiled frame playback data. Two containers are accepted:
//
//   .clsframes   our own container: logical 16-bit values, named channels
//   .fseq        Falcon Player v2: 8-bit channels, no names, fixed step
//
// Both become the same in-memory shape: frame_count frames of `channels`
// unsigned 16-bit values, sampled at frame_step_ms. Values are logical, never
// device codes: level 0..65535 is 0..100 %, state is 0 or 65535, colour
// components are 0..65535. Gamma, PWM counts and DMX slots are applied by the
// output driver from the rig patch.
//
// CLSF layout (little endian):
//   0   4  "CLSF"
//   4   2  version (1)
//   6   4  manifest length in bytes
//   10  n  manifest, UTF-8 JSON
//   10+n   payload: frame_count * channels uint16
//
// FSEQ v2: 32-byte header, "FSEQ"/"PSEQ" magic, uncompressed, non-sparse.
// Channel data is frame-major, one byte per channel, padded to whole 512
// channel universes by our exporter.

typedef struct {
    uint32_t frame_step_ms;
    uint32_t duration_ms;
    uint32_t frame_count;
    uint32_t channels;
    uint16_t *data;        // frame_count * channels
    char     *manifest;    // JSON text, for diagnostics
    char    **keys;        // logical channel names, may be empty for raw FSEQ
    int       key_count;
    int       source;      // 0 = CLSF, 1 = FSEQ
} ClsFrames;

#define CLSF_SOURCE_CLSF 0
#define CLSF_SOURCE_FSEQ 1

// Load and validate either container. Returns 0, or -1 with a message in err.
// Rejects wrong magic/version, compression, sparse ranges, truncated payloads,
// zero frame intervals and count mismatches before any output is enabled.
int clsframes_load(const char *path, ClsFrames *out, char *err, size_t errlen);

void clsframes_free(ClsFrames *f);

// Value of one channel at a time. Frames cover [0, duration_ms); the index is
// floor(t_ms / frame_step_ms). Out-of-range times clamp. Returns 0 for an
// invalid channel.
uint16_t clsframes_value(const ClsFrames *f, uint32_t t_ms, int channel);

// Index of a logical channel name ("cab.level", "front.color.g"), or -1.
int clsframes_channel_for(const ClsFrames *f, const char *key);

// 1 if the file starts with CLSF, FSEQ or PSEQ; used to pick the loader by
// content instead of trusting an extension.
int frames_is_frame_file(const char *path);

#endif
