#include "cls2.h"
#include "legacy_pattern.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>

static void seterr(char *err, size_t n, const char *fmt, long a, long b) {
    if (err && n) snprintf(err, n, fmt, a, b);
}

void cls2_free(Cls2Show *s) {
    free(s->f);
    free(s->start);
    memset(s, 0, sizeof *s);
}

// Q value of channel c of frame k at time t_us (t_us >= frame start).
static uint16_t frame_value_q(const Cls2Show *s, size_t k, int c, int64_t t_us) {
    const Cls2Frame *fr = &s->f[k];
    int32_t a = s->start[k][c];
    int32_t b = (int32_t)fr->v[c] * CLS2_Q_PER_PERMILLE;
    int64_t fade_us = (int64_t)fr->fade_ms * 1000;
    int64_t el = t_us - (int64_t)fr->t_ms * 1000;
    if (fade_us <= 0 || el >= fade_us) return (uint16_t)b;
    if (el < 0) el = 0;
    return (uint16_t)(a + (int64_t)(b - a) * el / fade_us);
}

int cls2_finalize(Cls2Show *s, char *err, size_t errlen) {
    s->start = calloc(s->count ? s->count : 1, sizeof *s->start);
    if (!s->start) { seterr(err, errlen, "out of memory%ld%ld", 0, 0); return -1; }
    uint32_t end = 0;
    for (size_t k = 0; k < s->count; ++k) {
        for (int c = 0; c < s->channels; ++c)
            s->start[k][c] = (k == 0) ? 0
                : frame_value_q(s, k - 1, c, (int64_t)s->f[k].t_ms * 1000);
        uint32_t e = s->f[k].t_ms + s->f[k].fade_ms;
        if (e > end) end = e;
    }
    s->end_ms = end;
    return 0;
}

void cls2_eval_masked(const Cls2Show *s, size_t *cursor, int64_t t_us,
                      uint16_t out[CLS2_MAX_CH], uint16_t hard_mask) {
    // Cursor holds (index of active frame + 1); 0 means "before first frame".
    size_t cur = *cursor;
    if (cur > 0 && (int64_t)s->f[cur - 1].t_ms * 1000 > t_us) cur = 0;   // went backwards
    while (cur < s->count && (int64_t)s->f[cur].t_ms * 1000 <= t_us) cur++;
    *cursor = cur;
    for (int c = 0; c < CLS2_MAX_CH; ++c) {
        if (cur == 0 || c >= s->channels) { out[c] = 0; continue; }
        if (hard_mask & (1u << c)) {
            // Switch: follow the row's target, not the interpolated fade.
            out[c] = s->f[cur - 1].v[c] ? CLS2_Q_MAX : 0;
        } else {
            out[c] = frame_value_q(s, cur - 1, c, t_us);
        }
    }
}

void cls2_eval(const Cls2Show *s, size_t *cursor, int64_t t_us, uint16_t out[CLS2_MAX_CH]) {
    cls2_eval_masked(s, cursor, t_us, out, 0);
}

// ------------------------------------------------------------------
// Parsing
// ------------------------------------------------------------------
static int grow(Cls2Show *s, size_t *cap) {
    if (s->count < *cap) return 0;
    size_t nc = *cap ? *cap * 2 : 1024;
    Cls2Frame *nf = realloc(s->f, nc * sizeof *nf);
    if (!nf) return -1;
    s->f = nf; *cap = nc;
    return 0;
}

// Parse a percent token (0..100, optional decimals) into tenths of a percent.
static const char *parse_pct(const char *p, unsigned long *permille) {
    while (*p == ' ' || *p == '\t' || *p == ',') p++;
    if (!isdigit((unsigned char)*p) && *p != '.') return NULL;
    char *end;
    double v = strtod(p, &end);
    if (end == p || v < 0.0 || v > 100.0) return NULL;
    *permille = (unsigned long)(v * 10.0 + 0.5);
    return end;
}

// Parse an unsigned integer token. Returns pointer past it or NULL.
static const char *parse_uint(const char *p, unsigned long max, unsigned long *out) {
    while (*p == ' ' || *p == '\t' || *p == ',') p++;
    if (!isdigit((unsigned char)*p)) return NULL;
    char *end;
    errno = 0;
    unsigned long v = strtoul(p, &end, 10);
    if (errno || v > max) return NULL;
    *out = v;
    return end;
}

int cls2_load(const char *path, Cls2Show *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    FILE *fp = fopen(path, "r");
    if (!fp) { if (err) snprintf(err, errlen, "cannot open %s: %s", path, strerror(errno)); return -1; }

    char line[512];
    long ln = 0;
    size_t cap = 0;
    uint32_t last_t = 0;
    int have_header = 0;

    while (fgets(line, sizeof line, fp)) {
        ln++;
        char *h = strchr(line, '#');
        if (h) *h = 0;
        const char *p = line;
        while (isspace((unsigned char)*p)) p++;
        if (!*p) continue;

        if (!have_header) {
            unsigned long n;
            if (strncmp(p, "CLS2", 4) != 0 || !(p = parse_uint(p + 4, CLS2_MAX_CH, &n)) || n < 1) {
                seterr(err, errlen, "line %ld: expected header 'CLS2 <channels 1..16>'%ld", ln, 0);
                goto fail;
            }
            out->channels = (int)n;
            have_header = 1;
            continue;
        }

        if (out->count >= CLS2_MAX_FRAMES) { seterr(err, errlen, "line %ld: too many frames (max %ld)", ln, CLS2_MAX_FRAMES); goto fail; }
        if (grow(out, &cap) < 0) { seterr(err, errlen, "out of memory%ld%ld", 0, 0); goto fail; }

        Cls2Frame *fr = &out->f[out->count];
        memset(fr, 0, sizeof *fr);
        unsigned long t, fade, v;
        if (!(p = parse_uint(p, 0xFFFFFFu, &t)) || !(p = parse_uint(p, 65535, &fade))) {
            seterr(err, errlen, "line %ld: bad time/fade%ld", ln, 0); goto fail;
        }
        for (int c = 0; c < out->channels; ++c) {
            if (!(p = parse_pct(p, &v))) {
                seterr(err, errlen, "line %ld: need %ld brightness values (0..100)", ln, out->channels); goto fail;
            }
            fr->v[c] = (uint16_t)v;
        }
        while (isspace((unsigned char)*p)) p++;
        if (*p) { seterr(err, errlen, "line %ld: extra data after %ld channels", ln, out->channels); goto fail; }
        if (t < last_t) { seterr(err, errlen, "line %ld: timestamp goes backwards%ld", ln, 0); goto fail; }
        fr->t_ms = (uint32_t)t; fr->fade_ms = (uint32_t)fade;
        last_t = fr->t_ms;
        out->count++;
    }
    fclose(fp);
    if (!have_header) { if (err) snprintf(err, errlen, "empty file"); cls2_free(out); return -1; }
    if (cls2_finalize(out, err, errlen) < 0) { cls2_free(out); return -1; }
    return 0;
fail:
    fclose(fp);
    cls2_free(out);
    return -1;
}

int cls2_write(const char *path, const Cls2Show *s, char *err, size_t errlen) {
    FILE *fp = fopen(path, "w");
    if (!fp) { if (err) snprintf(err, errlen, "cannot write %s: %s", path, strerror(errno)); return -1; }
    fprintf(fp, "CLS2 %d\n", s->channels);
    for (size_t k = 0; k < s->count; ++k) {
        const Cls2Frame *fr = &s->f[k];
        fprintf(fp, "%u %u", fr->t_ms, fr->fade_ms);
        for (int c = 0; c < s->channels; ++c) {
            if (fr->v[c] % 10 == 0) fprintf(fp, " %u", fr->v[c] / 10);
            else fprintf(fp, " %.1f", fr->v[c] / 10.0);
        }
        fputc('\n', fp);
    }
    if (fclose(fp) != 0) {
        if (err) snprintf(err, errlen, "write failed for %s: %s", path, strerror(errno));
        return -1;
    }
    return 0;
}

int cls2_is_cls2_file(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;
    char line[256];
    int is_cls2 = 0;
    while (fgets(line, sizeof line, fp)) {
        const char *p = line;
        while (isspace((unsigned char)*p)) p++;
        if (!*p || *p == '#') continue;
        is_cls2 = (strncmp(p, "CLS2", 4) == 0);
        break;
    }
    fclose(fp);
    return is_cls2;
}

int cls2_load_legacy(const char *path, Cls2Show *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    FILE *fp = fopen(path, "r");
    if (!fp) { if (err) snprintf(err, errlen, "cannot open %s: %s", path, strerror(errno)); return -1; }
    out->channels = 8;
    char line[128];
    size_t cap = 0;
    uint32_t t = 0;
    while (fgets(line, sizeof line, fp)) {
        LegacyRecord rec;
        if (!legacy_parse_line(line, &rec)) continue;
        if (out->count >= CLS2_MAX_FRAMES || grow(out, &cap) < 0) break;
        Cls2Frame *fr = &out->f[out->count++];
        memset(fr, 0, sizeof *fr);

        if (rec.has_time) {
            // Absolute row: instant switch at that show time, as a fade-0 row.
            uint32_t when = rec.time_ms < t ? t : rec.time_ms;   // keep non-decreasing
            fr->t_ms = when;
            t = when;
        } else {
            int dur = rec.duration_ms;
            if (dur < 10) dur = 10;
            dur = ((dur + 5) / 10) * 10;                  // same 10 ms rounding as legacy
            fr->t_ms = t;
            t += (uint32_t)dur;
        }

        for (int i = 0; i < 8; ++i)
            fr->v[i] = (rec.bits & (0x80u >> i)) ? 1000 : 0;
    }
    fclose(fp);
    if (out->count == 0) { if (err) snprintf(err, errlen, "no pattern records in %s", path); cls2_free(out); return -1; }
    if (cls2_finalize(out, err, errlen) < 0) { cls2_free(out); return -1; }
    if (t > out->end_ms) out->end_ms = t;             // last pattern holds for its duration
    return 0;
}
