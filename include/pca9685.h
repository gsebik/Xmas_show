#ifndef PCA9685_H
#define PCA9685_H

#include <stdint.h>

// Minimal PCA9685 16-channel 12-bit PWM driver over Linux i2c-dev
// (no libi2c needed). Single chip, module-global state.
//
// Pass dev = "mock" to run without hardware (writes are discarded but
// counted) -- used by host tests.

#define PCA9685_CHANNELS 16
#define PCA9685_OSC_HZ   25000000.0   // nominal internal oscillator (+/-~5-10%)

// Open the bus device and select the chip. Returns 0 or -1 (errno set).
int pca9685_open(const char *dev, int addr);
void pca9685_close(void);

// Set PWM frequency (24..1526 Hz achievable), output polarity and
// totem-pole drive. osc_hz = measured oscillator (0 = nominal 25 MHz).
// If the chip is already running with identical settings nothing is
// written, so outputs do not blink when a new song starts.
// *actual_hz receives the real frequency after prescale rounding.
int pca9685_configure(double freq_hz, double osc_hz, int invert,
                      double *actual_hz, int *prescale_out);

// Write n channels starting at `first` in ONE I2C burst (auto-increment).
// vals are 12-bit (0..4095): 0 = hard off, 4095 = hard on (no PWM glitch).
// ON edges are staggered per channel to avoid simultaneous current surge.
// Returns 0 or -1.
int pca9685_write(int first, int n, const uint16_t *vals);

// Hard off for all 16 channels (single ALL_LED register write).
int pca9685_all_off(void);

// Bytes on the wire for a burst of n channels (address + reg + 4n data).
int pca9685_burst_bytes(int n);

// I2C bus clock in Hz as configured in the device tree for the adapter
// behind `dev` (e.g. /dev/i2c-1 -> 100000 or 400000). 0 if unknown.
long pca9685_bus_baud(const char *dev);

// Number of failed transactions since open.
long pca9685_error_count(void);

#endif
