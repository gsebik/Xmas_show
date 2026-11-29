#ifndef CLS2_H
#define CLS2_H

#include <stdint.h>
#include <stddef.h>

// CLS2: multichannel brightness keyframes with per-frame fades.
//
// Text format (whitespace separated, '#' starts a comment):
//
//   CLS2 8                      <- header: number of channels (1..16)
//   # time_ms fade_ms  ch0 ch1 ... ch7     (brightness 0..100 %)
//   0       0          0   0   ...   0
//   1000    500        100 12.5 ...  0
//
// Meaning: at absolute time `time_ms`, fade from the CURRENT brightness
// (even if an earlier fade is still running) to the listed 0..100 % targets (decimals allowed, 0.1 % steps)
// over `fade_ms`. fade 0 = instant (use for blinking). Timestamps must be
// non-decreasing. The show ends at last time + its fade.
//
// A row's fade applies to every channel at once, so a generator that needs
// independent per-lamp motion must insert rows and carry the other lamps'
// in-progress values on them (see the worked example in docs/PWM.md).
// Rows with the same timestamp are applied in order: each starts from where
// the previous one reached at that instant.
//
// Brightness is PERCEIVED brightness: the engine applies a gamma
// curve before they reach the 12-bit PWM, and fades interpolate in the
// perceptual domain so a fade 0->100 looks linear to the eye.

#define CLS2_MAX_CH     16
#define CLS2_MAX_FRAMES 200000
#define CLS2_Q_PER_PERMILLE 64
#define CLS2_Q_MAX      64000

typedef struct {
    uint32_t t_ms;
    uint32_t fade_ms;
    uint16_t v[CLS2_MAX_CH];          // target brightness, tenths of a percent (0..1000)
} Cls2Frame;

typedef struct {
    int        channels;
    size_t     count;
    Cls2Frame *f;
    uint16_t (*start)[CLS2_MAX_CH];   // Q value each fade starts from (precomputed)
    uint32_t   end_ms;
} Cls2Show;

// Load a CLS2 text file. Returns 0, or -1 with a message in err.
int  cls2_load(const char *path, Cls2Show *out, char *err, size_t errlen);

// Load a legacy "TTTT BBBB.BBBB" pattern file as CLS2 (fade 0, 0/100 %).
// Bit order matches the old GPIO mapping: leftmost bit -> channel 0.
int  cls2_load_legacy(const char *path, Cls2Show *out, char *err, size_t errlen);

// Write a show as CLS2 text (used by the converter and tests).
int  cls2_write(const char *path, const Cls2Show *s, char *err, size_t errlen);

// 1 if the file's first non-comment line starts with "CLS2", 0 otherwise
// (legacy on/off file). Lets the player choose by content, so a legacy file
// saved with a .cls2 name still plays instead of failing.
int  cls2_is_cls2_file(const char *path);

void cls2_free(Cls2Show *s);

// Finalize a show built in memory (sets start[] and end_ms). `f` must be
// malloc'd and is owned by the show afterwards.
int  cls2_finalize(Cls2Show *s, char *err, size_t errlen);

// Brightness of every channel at show time t_us (microseconds), in Q units:
// 0..CLS2_Q_MAX == 0..100 % (64 units per 0.1 %). *cursor carries state between
// calls; start at 0 and call with non-decreasing t_us for O(1) per call. Going backwards is
// handled (rescans).
void cls2_eval(const Cls2Show *s, size_t *cursor, int64_t t_us, uint16_t out_q[CLS2_MAX_CH]);

// Same, but channels whose bit is set in hard_mask are switches: they take
// their TARGET value only (full on for any non-zero target, full off for
// zero) with no fade. Used for the red/white relay, which must not be
// driven at intermediate duty cycles.
void cls2_eval_masked(const Cls2Show *s, size_t *cursor, int64_t t_us,
                      uint16_t out_q[CLS2_MAX_CH], uint16_t hard_mask);

#endif
