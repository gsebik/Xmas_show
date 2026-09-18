#ifndef GPIO_H
#define GPIO_H

#include <stdint.h>

// GPIO base addresses for different Pi models
#if defined(RPI4)
    #define GPIO_BASE_ADDR 0xFE200000  // BCM2711 (Pi 4)
#elif defined(RPI2) || defined(RPI3)
    #define GPIO_BASE_ADDR 0x3F200000  // BCM2836/BCM2837 (Pi 2, 3)
#else
    #define GPIO_BASE_ADDR 0x20200000  // BCM2835 (Pi 1, Zero)
#endif

#define GPIO_LEN 0xB4

extern volatile uint32_t *gpio;

extern const unsigned int led_lines[8];

void gpio_init(void);
void gpio_cleanup(void);
void gpio_all_off(const unsigned int *lines, int count);
void gpio_set_outputs(const unsigned int *lines, int count);

// Set each line to values[i] (0 or 1), one atomic register write for all
// sets and one for all clears. values[] is indexed the same as lines[].
void gpio_write_bits(const unsigned int *lines, int count, const int *values);

// Read the actual driven level of each line back from hardware (GPLEV0),
// not a software shadow -- used so direct-IO state reported over MQTT
// always reflects reality, even after a process restart.
void gpio_read_bits(const unsigned int *lines, int count, int *values_out);

#endif
