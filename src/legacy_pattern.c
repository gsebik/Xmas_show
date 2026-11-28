#include "legacy_pattern.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const char *skip_ws(const char *p) {
    while (*p && isspace((unsigned char)*p)) ++p;
    return p;
}

// Unsigned decimal; stops at the first non-digit.
static int parse_uint(const char *p, const char **end, uint32_t *out) {
    uint32_t v = 0;
    if (!isdigit((unsigned char)*p)) return -1;
    while (isdigit((unsigned char)*p)) {
        if (v > (UINT32_MAX - 9u) / 10u) return -1;
        v = v * 10u + (uint32_t)(*p - '0');
        ++p;
    }
    *end = p;
    *out = v;
    return 0;
}

int legacy_parse_time(const char *s, uint32_t *ms_out) {
    const char *end;
    uint32_t v;

    if (parse_uint(s, &end, &v) < 0) return -1;

    if (*end == '\0') {                 // plain milliseconds
        *ms_out = v;
        return 0;
    }
    if (*end != ':') return -1;         // M:SS[.mmm]

    uint32_t min = v, sec;
    if (parse_uint(end + 1, &end, &sec) < 0 || sec >= 60) return -1;

    uint32_t frac = 0;
    if (*end == '.') {
        const char *q = end + 1;
        int digits = 0;
        while (isdigit((unsigned char)*q)) {
            if (digits < 3) { frac = frac * 10u + (uint32_t)(*q - '0'); ++digits; }
            ++q;
        }
        if (digits == 0) return -1;
        while (digits < 3) { frac *= 10u; ++digits; }
        end = q;
    }
    if (*end != '\0') return -1;

    uint64_t total = (uint64_t)min * 60000u + (uint64_t)sec * 1000u + frac;
    if (total > UINT32_MAX) return -1;
    *ms_out = (uint32_t)total;
    return 0;
}

int legacy_parse_line(const char *line, LegacyRecord *out) {
    memset(out, 0, sizeof *out);

    const char *p = skip_ws(line);
    if (*p == '\0' || *p == '#') return 0;

    // First field: time (relative duration or @absolute).
    char tbuf[32];
    size_t n = 0;
    while (*p && !isspace((unsigned char)*p)) {
        if (n + 1 >= sizeof tbuf) return 0;
        tbuf[n++] = *p++;
    }
    tbuf[n] = '\0';
    if (n == 0) return 0;

    // Second field: the 8 bits.
    p = skip_ws(p);
    char bbuf[32];
    n = 0;
    while (*p && !isspace((unsigned char)*p)) {
        if (n + 1 >= sizeof bbuf) return 0;
        bbuf[n++] = *p++;
    }
    bbuf[n] = '\0';
    if (n == 0) return 0;

    uint8_t bits = 0;
    int nbits = 0;
    for (const char *q = bbuf; *q; ++q) {
        if (*q == '.') continue;
        if (*q != '0' && *q != '1') return 0;
        if (nbits >= 8) return 0;               // more than 8 bits
        bits = (uint8_t)((bits << 1) | (uint8_t)(*q - '0'));
        ++nbits;
    }
    if (nbits == 0) return 0;
    if (nbits < 8) bits = (uint8_t)(bits << (8 - nbits));   // pad right, like the old loader
    out->bits = bits;

    if (tbuf[0] == '@') {
        uint32_t t;
        if (legacy_parse_time(tbuf + 1, &t) < 0) return 0;
        out->has_time = 1;
        out->time_ms = t;
    } else {
        char *end;
        long d = strtol(tbuf, &end, 10);
        if (end == tbuf || *end != '\0' || d <= 0) return 0;
        out->duration_ms = (int)d;
    }
    return 1;
}
