#include "clsframes.h"
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

static uint16_t rd16(const unsigned char *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static unsigned char *read_file(const char *path, size_t *size, char *err, size_t errlen) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err && errlen) snprintf(err, errlen, "cannot open %s: %s", path, strerror(errno));
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        if (err && errlen) snprintf(err, errlen, "seek failed on %s", path);
        fclose(f);
        return NULL;
    }
    long n = ftell(f);
    if (n < 0) {
        if (err && errlen) snprintf(err, errlen, "cannot size %s", path);
        fclose(f);
        return NULL;
    }
    rewind(f);
    unsigned char *buf = malloc((size_t)n + 1);
    if (!buf) {
        if (err && errlen) snprintf(err, errlen, "out of memory reading %s", path);
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        if (err && errlen) snprintf(err, errlen, "short read on %s", path);
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    buf[n] = '\0';
    *size = (size_t)n;
    return buf;
}

static void free_keys(ClsFrames *f) {
    for (int i = 0; i < f->key_count; i++) free(f->keys[i]);
    free(f->keys);
    f->keys = NULL;
    f->key_count = 0;
}

// Extract "scalars": [ { "key": "cab.level", ... }, ... ] from a manifest.
static void load_keys_from_manifest(ClsFrames *f, const char *json) {
    char err[80];
    JsonValue *root = json_parse(json, err, sizeof err);
    if (!root) return;
    JsonValue *scalars = json_get(root, "scalars");
    if (scalars && scalars->type == JSON_ARRAY && scalars->count > 0) {
        f->keys = calloc((size_t)scalars->count, sizeof *f->keys);
        if (f->keys) {
            for (int i = 0; i < scalars->count; i++) {
                const char *k = json_get_string(scalars->items[i], "key");
                f->keys[i] = strdup(k ? k : "");
                if (f->keys[i]) f->key_count = i + 1;
                else break;
            }
        }
    }
    json_free(root);
}

// An FSEQ has no channel names. Our exporter writes a sibling
// "<file>.json" manifest; load names from it when present.
static void load_fseq_sidecar(ClsFrames *f, const char *path) {
    char side[1024];
    snprintf(side, sizeof side, "%s.json", path);
    FILE *tf = fopen(side, "rb");
    if (!tf) return;
    fclose(tf);
    size_t n = 0;
    char err[80];
    unsigned char *buf = read_file(side, &n, err, sizeof err);
    if (!buf) return;
    load_keys_from_manifest(f, (const char *)buf);
    free(buf);
}

// ----------------------------------------------------------------
// CLSF
// ----------------------------------------------------------------
static int load_clsf(const unsigned char *buf, size_t size, ClsFrames *out, char *err, size_t errlen) {
    if (size < 10) {
        if (err && errlen) snprintf(err, errlen, "CLSF file is too short");
        return -1;
    }
    uint16_t version = rd16(buf + 4);
    if (version != 1) {
        if (err && errlen) snprintf(err, errlen, "unsupported CLSF version %u", version);
        return -1;
    }
    uint32_t header_len = rd32(buf + 6);
    if (header_len == 0 || 10 + (size_t)header_len > size) {
        if (err && errlen) snprintf(err, errlen, "truncated CLSF manifest");
        return -1;
    }

    char *manifest = malloc((size_t)header_len + 1);
    if (!manifest) {
        if (err && errlen) snprintf(err, errlen, "out of memory");
        return -1;
    }
    memcpy(manifest, buf + 10, header_len);
    manifest[header_len] = '\0';

    char jerr[80];
    JsonValue *root = json_parse(manifest, jerr, sizeof jerr);
    if (!root) {
        if (err && errlen) snprintf(err, errlen, "bad CLSF manifest: %s", jerr);
        free(manifest);
        return -1;
    }
    const char *format = json_get_string(root, "format");
    if (!format || strcmp(format, "cls-frames") != 0) {
        if (err && errlen) snprintf(err, errlen, "CLSF manifest format is not cls-frames");
        json_free(root);
        free(manifest);
        return -1;
    }
    int step = json_get_int(root, "frameStepMs", 0);
    int channels = json_get_int(root, "channelCount", 0);
    int count = json_get_int(root, "frameCount", 0);
    int duration = json_get_int(root, "durationMs", 0);
    json_free(root);

    if (step <= 0 || channels <= 0 || channels > 65536 || count <= 0) {
        if (err && errlen) snprintf(err, errlen, "invalid CLSF counts (step %d, channels %d, frames %d)",
                                    step, channels, count);
        free(manifest);
        return -1;
    }

    size_t need = (size_t)count * (size_t)channels * 2;
    size_t have = size - 10 - header_len;
    if (have < need) {
        if (err && errlen) snprintf(err, errlen, "truncated CLSF payload (%zu of %zu bytes)", have, need);
        free(manifest);
        return -1;
    }

    uint16_t *data = malloc(need ? need : 2);
    if (!data) {
        if (err && errlen) snprintf(err, errlen, "out of memory");
        free(manifest);
        return -1;
    }
    const unsigned char *p = buf + 10 + header_len;
    for (size_t i = 0; i < (size_t)count * (size_t)channels; i++) data[i] = rd16(p + i * 2);

    out->frame_step_ms = (uint32_t)step;
    out->duration_ms = duration > 0 ? (uint32_t)duration : (uint32_t)(count * step);
    out->frame_count = (uint32_t)count;
    out->channels = (uint32_t)channels;
    out->data = data;
    out->manifest = manifest;
    out->source = CLSF_SOURCE_CLSF;
    return 0;
}

// ----------------------------------------------------------------
// FSEQ v2
// ----------------------------------------------------------------
static int load_fseq(const unsigned char *buf, size_t size, ClsFrames *out, char *err, size_t errlen) {
    if (size < 32) {
        if (err && errlen) snprintf(err, errlen, "FSEQ file is too short");
        return -1;
    }
    int major = buf[7];
    if (major != 2) {
        if (err && errlen) snprintf(err, errlen, "unsupported FSEQ version %d", major);
        return -1;
    }
    unsigned compression = buf[20] & 0x0f;
    if (compression != 0) {
        if (err && errlen) snprintf(err, errlen, "compressed FSEQ is not supported");
        return -1;
    }
    if (buf[21] != 0) {
        if (err && errlen) snprintf(err, errlen, "FSEQ compression blocks are not supported");
        return -1;
    }
    if (buf[22] != 0) {
        if (err && errlen) snprintf(err, errlen, "sparse FSEQ is not supported");
        return -1;
    }
    uint32_t header_size = rd16(buf + 8);
    uint32_t offset = rd16(buf + 4);
    if (header_size < 32) {
        if (err && errlen) snprintf(err, errlen, "bad FSEQ header size %u", header_size);
        return -1;
    }
    if (offset < header_size) offset = header_size;
    uint32_t channels = rd32(buf + 10);
    uint32_t count = rd32(buf + 14);
    unsigned step = buf[18];
    if (channels == 0 || channels > 65536 || count == 0 || step == 0) {
        if (err && errlen) snprintf(err, errlen, "invalid FSEQ counts (channels %u, frames %u, step %u)",
                                    channels, count, step);
        return -1;
    }
    if ((uint64_t)offset + (uint64_t)count * channels > size) {
        if (err && errlen) snprintf(err, errlen, "truncated FSEQ payload");
        return -1;
    }

    uint16_t *data = malloc((size_t)count * channels * sizeof *data);
    if (!data) {
        if (err && errlen) snprintf(err, errlen, "out of memory");
        return -1;
    }
    const unsigned char *p = buf + offset;
    size_t total = (size_t)count * channels;
    for (size_t i = 0; i < total; i++) data[i] = (uint16_t)(p[i] * 257u);

    char *manifest = malloc(256);
    if (manifest)
        snprintf(manifest, 256,
                 "{\"format\":\"fseq\",\"version\":\"2.%u\",\"frameStepMs\":%u,"
                 "\"durationMs\":%u,\"frameCount\":%u,\"channelCount\":%u}",
                 buf[6], step, count * step, count, channels);

    out->frame_step_ms = step;
    out->duration_ms = count * step;
    out->frame_count = count;
    out->channels = channels;
    out->data = data;
    out->manifest = manifest;
    out->source = CLSF_SOURCE_FSEQ;
    return 0;
}

// ----------------------------------------------------------------
// Public
// ----------------------------------------------------------------
int clsframes_load(const char *path, ClsFrames *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    size_t size = 0;
    unsigned char *buf = read_file(path, &size, err, errlen);
    if (!buf) return -1;

    int rc;
    if (size >= 4 && memcmp(buf, "CLSF", 4) == 0) {
        rc = load_clsf(buf, size, out, err, errlen);
        free(buf);
        if (rc == 0 && out->manifest) load_keys_from_manifest(out, out->manifest);
    } else if (size >= 4 && (memcmp(buf, "FSEQ", 4) == 0 || memcmp(buf, "PSEQ", 4) == 0)) {
        rc = load_fseq(buf, size, out, err, errlen);
        free(buf);
        if (rc == 0) load_fseq_sidecar(out, path);
    } else {
        if (err && errlen) snprintf(err, errlen, "%s is not a CLSF or FSEQ frame file", path);
        free(buf);
        return -1;
    }

    if (rc != 0) clsframes_free(out);
    return rc;
}

void clsframes_free(ClsFrames *f) {
    if (!f) return;
    free(f->data);
    free(f->manifest);
    free_keys(f);
    memset(f, 0, sizeof *f);
}

uint16_t clsframes_value(const ClsFrames *f, uint32_t t_ms, int channel) {
    if (!f || !f->data || channel < 0 || (uint32_t)channel >= f->channels) return 0;
    uint32_t idx = f->frame_step_ms ? t_ms / f->frame_step_ms : 0;
    if (idx >= f->frame_count) idx = f->frame_count - 1;
    return f->data[(size_t)idx * f->channels + (size_t)channel];
}

int clsframes_channel_for(const ClsFrames *f, const char *key) {
    if (!f || !key) return -1;
    for (int i = 0; i < f->key_count; i++)
        if (f->keys[i] && !strcmp(f->keys[i], key)) return i;
    return -1;
}

int frames_is_frame_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char m[4] = {0};
    size_t n = fread(m, 1, 4, f);
    fclose(f);
    if (n < 4) return 0;
    return memcmp(m, "CLSF", 4) == 0 || memcmp(m, "FSEQ", 4) == 0 || memcmp(m, "PSEQ", 4) == 0;
}
