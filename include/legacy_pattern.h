#ifndef LEGACY_PATTERN_H
#define LEGACY_PATTERN_H

#include <stdint.h>

// Parser for one line of a legacy on/off pattern file (the .txt files the
// web simulator produces). Three time forms are accepted, in any mix:
//
//   DDDD BBBB.BBBB            relative: hold this pattern for DDDD ms
//   @M:SS.mmm BBBB.BBBB       absolute: switch to this pattern at M:SS.mmm
//   @MILLISECONDS BBBB.BBBB   absolute: switch at that many ms
//
// BBBB.BBBB is 8 bits, leftmost = channel 0 (the '.' is optional and ignored,
// so "0000.0001" and "00000001" mean the same). Everything after the second
// field is ignored, so trailing comments do not break older files.
typedef struct {
    int      has_time;      // 1 = absolute @time record, 0 = relative
    uint32_t time_ms;       // absolute switch time (valid if has_time)
    int      duration_ms;   // hold time (valid if !has_time)
    uint8_t  bits;          // bit 7 = leftmost character (channel 0)
} LegacyRecord;

// Returns 1 if a record was parsed, 0 for a blank/comment/unknown line.
int legacy_parse_line(const char *line, LegacyRecord *out);

// Parse "@" time payload: "M:SS.mmm" or plain milliseconds.
// Returns 0 on success, -1 on a malformed or out-of-range value.
int legacy_parse_time(const char *s, uint32_t *ms_out);

#endif
