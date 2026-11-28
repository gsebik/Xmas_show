// Dump evaluated CLS2 brightness for cross-checking the web simulator's JS
// implementation against this C engine. Usage: cls2_dump file.cls2 [step_ms]
#include "cls2.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s file.cls2 [step_ms]\n", argv[0]); return 2; }
    Cls2Show s;
    char err[200];
    if (cls2_load(argv[1], &s, err, sizeof err) < 0) { fprintf(stderr, "%s\n", err); return 1; }

    int step = argc > 2 ? atoi(argv[2]) : 5;
    if (step < 1) step = 5;

    size_t cur = 0;
    for (int64_t t = 0; t <= (int64_t)s.end_ms; t += step) {
        uint16_t q[CLS2_MAX_CH];
        cls2_eval(&s, &cur, t * 1000, q);
        printf("%lld", (long long)t);
        for (int c = 0; c < s.channels; ++c) printf(" %u", q[c]);
        printf("\n");
    }
    cls2_free(&s);
    return 0;
}
