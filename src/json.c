#include "json.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

typedef struct {
    const char *p;
    const char *start;
    char       *err;
    size_t      errlen;
    int         failed;
} Parser;

static void fail(Parser *s, const char *msg) {
    if (s->failed) return;
    s->failed = 1;
    if (s->err && s->errlen)
        snprintf(s->err, s->errlen, "%s at byte %ld", msg, (long)(s->p - s->start));
}

static void skip_ws(Parser *s) {
    while (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r') s->p++;
}

static JsonValue *new_value(JsonType t) {
    JsonValue *v = calloc(1, sizeof *v);
    if (v) v->type = t;
    return v;
}

static char *parse_string(Parser *s) {
    if (*s->p != '"') { fail(s, "expected string"); return NULL; }
    s->p++;
    const char *begin = s->p;
    size_t cap = strlen(begin) + 1;
    char *out = malloc(cap);
    if (!out) { fail(s, "out of memory"); return NULL; }
    size_t n = 0;
    while (*s->p && *s->p != '"') {
        unsigned char c = (unsigned char)*s->p++;
        if (c == '\\') {
            char e = *s->p++;
            switch (e) {
            case '"':  out[n++] = '"';  break;
            case '\\': out[n++] = '\\'; break;
            case '/':  out[n++] = '/';  break;
            case 'b':  out[n++] = '\b'; break;
            case 'f':  out[n++] = '\f'; break;
            case 'n':  out[n++] = '\n'; break;
            case 'r':  out[n++] = '\r'; break;
            case 't':  out[n++] = '\t'; break;
            case 'u': {
                // Keep it simple: decode the low byte only. Keys we care about
                // are ASCII; this is not a general purpose JSON library.
                unsigned v = 0;
                for (int i = 0; i < 4; i++) {
                    char h = *s->p++;
                    v <<= 4;
                    if (h >= '0' && h <= '9') v |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') v |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') v |= (unsigned)(h - 'A' + 10);
                    else { fail(s, "bad \\u escape"); free(out); return NULL; }
                }
                out[n++] = (char)(v & 0xFF);
                break;
            }
            default:
                fail(s, "bad escape");
                free(out);
                return NULL;
            }
        } else {
            out[n++] = (char)c;
        }
    }
    if (*s->p != '"') { fail(s, "unterminated string"); free(out); return NULL; }
    s->p++;
    out[n] = '\0';
    return out;
}

static JsonValue *parse_value(Parser *s, int depth) {
    if (depth > 64) { fail(s, "nesting too deep"); return NULL; }
    skip_ws(s);
    char c = *s->p;
    if (c == '{') {
        s->p++;
        JsonValue *v = new_value(JSON_OBJECT);
        if (!v) { fail(s, "out of memory"); return NULL; }
        skip_ws(s);
        if (*s->p == '}') { s->p++; return v; }
        for (;;) {
            skip_ws(s);
            char *key = parse_string(s);
            if (!key) { json_free(v); return NULL; }
            skip_ws(s);
            if (*s->p != ':') { fail(s, "expected ':'"); free(key); json_free(v); return NULL; }
            s->p++;
            JsonValue *val = parse_value(s, depth + 1);
            if (!val) { free(key); json_free(v); return NULL; }
            JsonValue **nv = realloc(v->values, sizeof *nv * (size_t)(v->members + 1));
            char **nk = realloc(v->keys, sizeof *nk * (size_t)(v->members + 1));
            if (!nv || !nk) {
                if (nv) v->values = nv;
                if (nk) v->keys = nk;
                free(key); json_free(val); json_free(v);
                fail(s, "out of memory");
                return NULL;
            }
            v->values = nv;
            v->keys = nk;
            v->keys[v->members] = key;
            v->values[v->members] = val;
            v->members++;
            skip_ws(s);
            if (*s->p == ',') { s->p++; continue; }
            if (*s->p == '}') { s->p++; return v; }
            fail(s, "expected ',' or '}'");
            json_free(v);
            return NULL;
        }
    }
    if (c == '[') {
        s->p++;
        JsonValue *v = new_value(JSON_ARRAY);
        if (!v) { fail(s, "out of memory"); return NULL; }
        skip_ws(s);
        if (*s->p == ']') { s->p++; return v; }
        for (;;) {
            JsonValue *item = parse_value(s, depth + 1);
            if (!item) { json_free(v); return NULL; }
            JsonValue **ni = realloc(v->items, sizeof *ni * (size_t)(v->count + 1));
            if (!ni) { json_free(item); json_free(v); fail(s, "out of memory"); return NULL; }
            v->items = ni;
            v->items[v->count++] = item;
            skip_ws(s);
            if (*s->p == ',') { s->p++; continue; }
            if (*s->p == ']') { s->p++; return v; }
            fail(s, "expected ',' or ']'");
            json_free(v);
            return NULL;
        }
    }
    if (c == '"') {
        char *str = parse_string(s);
        if (!str) return NULL;
        JsonValue *v = new_value(JSON_STRING);
        if (!v) { free(str); fail(s, "out of memory"); return NULL; }
        v->string = str;
        return v;
    }
    if (!strncmp(s->p, "true", 4)) { s->p += 4; JsonValue *v = new_value(JSON_BOOL); if (v) v->boolean = 1; return v; }
    if (!strncmp(s->p, "false", 5)) { s->p += 5; JsonValue *v = new_value(JSON_BOOL); return v; }
    if (!strncmp(s->p, "null", 4)) { s->p += 4; return new_value(JSON_NULL); }

    // number
    errno = 0;
    char *end = NULL;
    double d = strtod(s->p, &end);
    if (end == s->p || errno != 0) { fail(s, "expected a value"); return NULL; }
    s->p = end;
    JsonValue *v = new_value(JSON_NUMBER);
    if (v) v->number = d;
    return v;
}

JsonValue *json_parse(const char *text, char *err, size_t errlen) {
    Parser s = { text, text, err, errlen, 0 };
    if (err && errlen) err[0] = '\0';
    JsonValue *v = parse_value(&s, 0);
    if (!v) return NULL;
    skip_ws(&s);
    if (*s.p) { fail(&s, "trailing data"); json_free(v); return NULL; }
    return v;
}

void json_free(JsonValue *v) {
    if (!v) return;
    free(v->string);
    for (int i = 0; i < v->count; i++) json_free(v->items[i]);
    free(v->items);
    for (int i = 0; i < v->members; i++) {
        free(v->keys[i]);
        json_free(v->values[i]);
    }
    free(v->keys);
    free(v->values);
    free(v);
}

JsonValue *json_get(const JsonValue *v, const char *key) {
    if (!v || v->type != JSON_OBJECT) return NULL;
    for (int i = 0; i < v->members; i++)
        if (!strcmp(v->keys[i], key)) return v->values[i];
    return NULL;
}

const char *json_get_string(const JsonValue *v, const char *key) {
    JsonValue *x = json_get(v, key);
    return x && x->type == JSON_STRING ? x->string : NULL;
}

double json_get_number(const JsonValue *v, const char *key, double fallback) {
    JsonValue *x = json_get(v, key);
    return x && x->type == JSON_NUMBER ? x->number : fallback;
}

int json_get_int(const JsonValue *v, const char *key, int fallback) {
    JsonValue *x = json_get(v, key);
    return x && x->type == JSON_NUMBER ? (int)x->number : fallback;
}

int json_get_bool(const JsonValue *v, const char *key, int fallback) {
    JsonValue *x = json_get(v, key);
    return x && x->type == JSON_BOOL ? x->boolean : fallback;
}
