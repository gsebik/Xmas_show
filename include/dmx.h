#ifndef DMX_H
#define DMX_H

#include <stdint.h>
#include <stddef.h>

// USB DMX output (FTDI-style serial adapters at 250 kbaud, 8N2).
//
// dmx_open("mock") makes an in-memory device for tests: dmx_send() records the
// last frame and dmx_last() reads it back. Any other name is opened as a
// character device.

typedef struct DmxOut DmxOut;

DmxOut *dmx_open(const char *device, char *err, size_t errlen);
void    dmx_close(DmxOut *d);

// Send one universe. `slots` points at 512 channel values (slot 1 at [0]);
// the DMX start code 0 is inserted automatically. Universe handling is a
// single-port, single-universe v1; universe must be 1.
int dmx_send(DmxOut *d, int universe, const uint8_t *slots, int count);

// Test/diagnostic: copy the last sent payload (without the start code).
int dmx_last(const DmxOut *d, uint8_t *slots, int count);

#endif
