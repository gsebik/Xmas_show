#ifndef RIG_H
#define RIG_H

#include <stddef.h>
#include "clsframes.h"

// A rig patch says where logical channels go on this installation. It is the
// only file that mentions hardware addresses, so the same show can run on the
// train, on DMX reflectors, or on both.
//
// JSON shape:
//
//   {
//     "format": "cls-rig", "version": 1,
//     "pwm": { "device": "/dev/i2c-1", "address": "0x40", "channels": 8,
//              "frequencyHz": 1000, "gamma": 2.2 },
//     "dmx": { "device": "/dev/dmx0", "universe": 1 },
//     "map": [
//       { "scalar": "cab.level",    "pwm": 0 },
//       { "scalar": "rw.state",     "pwm": 4, "switch": true },
//       { "scalar": "front.level",  "dmx": 100 },
//       { "scalar": "front.color.r","dmx": 101 },
//       { "scalar": "front.color.g","dmx": 102 },
//       { "scalar": "front.color.b","dmx": 103 }
//     ]
//   }
//
// A map entry names the show channel by "scalar" (the manifest key) or by
// "channel" (0-based frame channel index), for raw FSEQ files without names.
// "optional": true lets a rig be used with shows that lack that fixture.
// PWM channels are 0-based; DMX slots are 1-based.

#define RIG_MAX_MAP     512
#define RIG_DMX_SLOTS   512
#define RIG_PWM_CHANNELS 16

typedef struct {
    char key[64];      // logical channel name, empty when resolved by index
    int  index;        // 0-based frame channel, -1 when resolved by key
    int  pwm;          // PCA9685 channel 0..15, -1 = not mapped
    int  dmx;          // DMX slot 1..512, 0 = not mapped
    int  universe;     // 1-based DMX universe
    int  is_switch;    // relay: 0 or 100 only
    int  optional;     // do not fail when the show lacks this channel
} RigMap;

typedef struct {
    char   pwm_dev[64];
    int    pwm_addr;
    int    pwm_channels;
    double pwm_freq_hz;
    double pwm_gamma;
    char   dmx_dev[64];
    int    dmx_universe;
    RigMap map[RIG_MAX_MAP];
    int    count;
} Rig;

// The train's eight channels, in the documented wiring order, on PWM 0..7.
void rig_default_train(Rig *r);

// Load a *.rig.json patch. Returns 0, or -1 with a message in err.
int rig_load(const char *path, Rig *r, char *err, size_t errlen);

// Resolve logical names against a loaded show. Fails on an unknown required
// channel, a duplicate PWM channel, a duplicate DMX slot, or an out-of-range
// destination, before any output is enabled.
typedef struct {
    int pwm_index[RIG_PWM_CHANNELS];   // frame channel per PWM channel, -1 none
    int pwm_switch[RIG_PWM_CHANNELS];
    int pwm_used;                      // highest PWM channel + 1
    int dmx_index[RIG_DMX_SLOTS + 1];  // frame channel per 1-based slot, -1 none
    int dmx_switch[RIG_DMX_SLOTS + 1];
    int dmx_used;                      // highest DMX slot
} RigBound;

int rig_bind(const Rig *r, const ClsFrames *f, RigBound *b, char *err, size_t errlen);

// Write a readable default rig for editing.
int rig_write_default(const char *path);

#endif
