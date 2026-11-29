#ifndef CLSFRAMES_H
#define CLSFRAMES_H

#include <stdint.h>
#include <stddef.h>

// CLS compiled frames: logical 16-bit values at a fixed frame interval.
//
// File layout (little endian):
//   0   4  "CLSF"
//   4   2  version (1)
//   6   4  manifest length in bytes
//   10  n  manifest, UTF-8 JSON
//   10+n   payload: frame_count * channels uint16
//
// Values are logical, not device codes: level 0..65535 maps to 0..100 %,
// state is 0 or 65535, colour components are 0..65535. The output driver
// applies gamma, calibration and address mapping; none of that is here.
typedef struct {
    uint32_t frame_step_ms;
    uint32_t duration_ms;
    uint32_t frame_count;
    uint32_t channels;
    uint16_t *data;        // frame_count * channels
    char     *manifest;    // the JSON text, for diagnostics
} ClsFrames;

// Load and validate. Returns 0, or -1 with a message in err. Rejects wrong
// magic/version, a truncated header or payload, a zero frame interval, and
// counts that do not match the payload size.
int  clsframes_load(const char *path, ClsFrames *out, char *err, size_t errlen);

void clsframes_free(ClsFrames *f);

// Value of one channel at a time. Frames cover [0, duration_ms); the frame
// index is floor(t_ms / frame_step_ms). Out-of-range times clamp to the first
// or last frame. Returns 0 for an invalid channel.
uint16_t clsframes_value(const ClsFrames *f, uint32_t t_ms, int channel);

#endif
