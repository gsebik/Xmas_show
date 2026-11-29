#include "rig.h"
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rig_default_train(Rig *r) {
    memset(r, 0, sizeof *r);
    snprintf(r->pwm_dev, sizeof r->pwm_dev, "/dev/i2c-1");
    r->pwm_addr = 0x40;
    r->pwm_channels = 8;
    r->pwm_freq_hz = 1000.0;
    r->pwm_gamma = 2.2;
    r->dmx_dev[0] = '\0';
    r->dmx_universe = 1;

    static const char *keys[8] = {
        "cab.level", "strip.level", "rp.level", "fp.level",
        "rw.state", "top.level", "left.level", "right.level"
    };
    for (int i = 0; i < 8; i++) {
        RigMap *m = &r->map[r->count++];
        snprintf(m->key, sizeof m->key, "%s", keys[i]);
        // Key first; if a raw FSEQ has no channel names, fall back to the
        // same channel position, which is the train order an FSEQ exporter
        // uses when it writes the eight train channels in order.
        m->index = i;
        m->pwm = i;
        m->dmx = 0;
        m->universe = 1;
        m->is_switch = (i == 4);
        // The default rig is used when no patch is given; a show that only
        // drives some lamps should still play. An explicit rig file is
        // strict instead.
        m->optional = 1;
    }
}

static int parse_address(const JsonValue *v) {
    if (!v) return -1;
    if (v->type == JSON_NUMBER) return (int)v->number;
    if (v->type == JSON_STRING) {
        char *end = NULL;
        long n = strtol(v->string, &end, 0);
        if (end == v->string) return -1;
        return (int)n;
    }
    return -1;
}

int rig_load(const char *path, Rig *r, char *err, size_t errlen) {
    memset(r, 0, sizeof *r);
    rig_default_train(r);

    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err && errlen) snprintf(err, errlen, "cannot open rig %s", path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    if (n <= 0 || n > 4 * 1024 * 1024) {
        if (err && errlen) snprintf(err, errlen, "bad rig file size");
        fclose(f);
        return -1;
    }
    char *text = malloc((size_t)n + 1);
    if (!text) {
        if (err && errlen) snprintf(err, errlen, "out of memory");
        fclose(f);
        return -1;
    }
    if (fread(text, 1, (size_t)n, f) != (size_t)n) {
        if (err && errlen) snprintf(err, errlen, "short read on rig %s", path);
        free(text);
        fclose(f);
        return -1;
    }
    fclose(f);
    text[n] = '\0';

    char jerr[120];
    JsonValue *root = json_parse(text, jerr, sizeof jerr);
    free(text);
    if (!root) {
        if (err && errlen) snprintf(err, errlen, "rig JSON: %s", jerr);
        return -1;
    }

    const char *format = json_get_string(root, "format");
    if (!format || strcmp(format, "cls-rig") != 0) {
        if (err && errlen) snprintf(err, errlen, "rig format must be \"cls-rig\"");
        json_free(root);
        return -1;
    }
    int version = json_get_int(root, "version", 1);
    if (version != 1) {
        if (err && errlen) snprintf(err, errlen, "unsupported rig version %d", version);
        json_free(root);
        return -1;
    }

    JsonValue *pwm = json_get(root, "pwm");
    if (pwm) {
        const char *dev = json_get_string(pwm, "device");
        if (dev) snprintf(r->pwm_dev, sizeof r->pwm_dev, "%s", dev);
        int addr = parse_address(json_get(pwm, "address"));
        if (addr > 0) r->pwm_addr = addr;
        int ch = json_get_int(pwm, "channels", r->pwm_channels);
        if (ch >= 1 && ch <= RIG_PWM_CHANNELS) r->pwm_channels = ch;
        double freq = json_get_number(pwm, "frequencyHz", r->pwm_freq_hz);
        if (freq >= 24 && freq <= 1526) r->pwm_freq_hz = freq;
        double gamma = json_get_number(pwm, "gamma", r->pwm_gamma);
        if (gamma >= 1.0 && gamma <= 4.0) r->pwm_gamma = gamma;
    }

    JsonValue *dmx = json_get(root, "dmx");
    if (dmx) {
        const char *dev = json_get_string(dmx, "device");
        if (dev) snprintf(r->dmx_dev, sizeof r->dmx_dev, "%s", dev);
        r->dmx_universe = json_get_int(dmx, "universe", 1);
    }

    JsonValue *map = json_get(root, "map");
    if (!map || map->type != JSON_ARRAY || map->count == 0) {
        if (err && errlen) snprintf(err, errlen, "rig needs a non-empty map array");
        json_free(root);
        return -1;
    }

    r->count = 0;
    for (int i = 0; i < map->count; i++) {
        if (r->count >= RIG_MAX_MAP) {
            if (err && errlen) snprintf(err, errlen, "too many rig map entries");
            json_free(root);
            return -1;
        }
        JsonValue *e = map->items[i];
        if (!e || e->type != JSON_OBJECT) {
            if (err && errlen) snprintf(err, errlen, "map[%d] is not an object", i);
            json_free(root);
            return -1;
        }
        RigMap *m = &r->map[r->count];
        memset(m, 0, sizeof *m);
        const char *key = json_get_string(e, "scalar");
        if (key) snprintf(m->key, sizeof m->key, "%s", key);
        m->index = json_get_int(e, "channel", -1);
        m->pwm = json_get_int(e, "pwm", -1);
        m->dmx = json_get_int(e, "dmx", 0);
        m->universe = json_get_int(e, "universe", r->dmx_universe);
        m->is_switch = json_get_bool(e, "switch", 0);
        m->optional = json_get_bool(e, "optional", 0);

        if (!m->key[0] && m->index < 0) {
            if (err && errlen) snprintf(err, errlen, "map[%d]: give a scalar or channel", i);
            json_free(root);
            return -1;
        }
        if (m->pwm >= RIG_PWM_CHANNELS) {
            if (err && errlen) snprintf(err, errlen, "map[%d]: pwm channel %d out of range", i, m->pwm);
            json_free(root);
            return -1;
        }
        if (m->dmx < 0 || m->dmx > RIG_DMX_SLOTS) {
            if (err && errlen) snprintf(err, errlen, "map[%d]: dmx slot %d out of range", i, m->dmx);
            json_free(root);
            return -1;
        }
        if (m->pwm < 0 && m->dmx == 0) {
            if (err && errlen) snprintf(err, errlen, "map[%d]: no pwm or dmx destination", i);
            json_free(root);
            return -1;
        }
        if (m->universe < 1) {
            if (err && errlen) snprintf(err, errlen, "map[%d]: universe must be >= 1", i);
            json_free(root);
            return -1;
        }
        r->count++;
    }

    json_free(root);
    return 0;
}

int rig_bind(const Rig *r, const ClsFrames *f, RigBound *b, char *err, size_t errlen) {
    memset(b, 0, sizeof *b);
    for (int i = 0; i < RIG_PWM_CHANNELS; i++) b->pwm_index[i] = -1;
    for (int i = 0; i <= RIG_DMX_SLOTS; i++) b->dmx_index[i] = -1;

    for (int i = 0; i < r->count; i++) {
        const RigMap *m = &r->map[i];
        int idx = -1;
        if (m->key[0]) {
            idx = clsframes_channel_for(f, m->key);
            // Positional fallback only for a raw FSEQ with no names at all;
            // when the show does name its channels, a missing name must not
            // silently read a different channel.
            if (idx < 0 && f->key_count == 0 && m->index >= 0 &&
                (uint32_t)m->index < f->channels) idx = m->index;
            if (idx < 0 && m->optional) continue;
            if (idx < 0) {
                if (err && errlen)
                    snprintf(err, errlen, "rig maps \"%s\", which the show does not contain", m->key);
                return -1;
            }
        } else {
            idx = m->index;
            if (idx < 0 || (uint32_t)idx >= f->channels) {
                if (m->optional) continue;
                if (err && errlen)
                    snprintf(err, errlen, "rig maps channel %d, but the show has %u", idx, f->channels);
                return -1;
            }
        }

        if (m->pwm >= 0) {
            if (b->pwm_index[m->pwm] >= 0) {
                if (err && errlen) snprintf(err, errlen, "two channels map to PWM %d", m->pwm);
                return -1;
            }
            b->pwm_index[m->pwm] = idx;
            b->pwm_switch[m->pwm] = m->is_switch;
            if (m->pwm + 1 > b->pwm_used) b->pwm_used = m->pwm + 1;
        }
        if (m->dmx > 0) {
            if (b->dmx_index[m->dmx] >= 0) {
                if (err && errlen) snprintf(err, errlen, "two channels map to DMX slot %d", m->dmx);
                return -1;
            }
            b->dmx_index[m->dmx] = idx;
            b->dmx_switch[m->dmx] = m->is_switch;
            if (m->dmx > b->dmx_used) b->dmx_used = m->dmx;
        }
    }
    return 0;
}

int rig_write_default(const char *path) {
    Rig r;
    rig_default_train(&r);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f,
        "{\n  \"format\": \"cls-rig\",\n  \"version\": 1,\n"
        "  \"pwm\": { \"device\": \"%s\", \"address\": \"0x%02X\", \"channels\": %d,\n"
        "           \"frequencyHz\": %.0f, \"gamma\": %.2f },\n"
        "  \"dmx\": { \"device\": \"\", \"universe\": 1 },\n"
        "  \"map\": [\n", r.pwm_dev, r.pwm_addr, r.pwm_channels, r.pwm_freq_hz, r.pwm_gamma);
    for (int i = 0; i < r.count; i++) {
        fprintf(f, "    { \"scalar\": \"%s\", \"pwm\": %d%s }%s\n",
                r.map[i].key, r.map[i].pwm,
                r.map[i].is_switch ? ", \"switch\": true" : "",
                i + 1 < r.count ? "," : "");
    }
    fprintf(f, "  ]\n}\n");
    fclose(f);
    return 0;
}
