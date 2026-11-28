#ifndef PLAYER_H
#define PLAYER_H

#include <stdint.h>
#include <signal.h>

// Global stop flag - set by signal handler in main.c
extern volatile sig_atomic_t stop_requested;

void play_song(const char *base_name);
void reset_runtime_state(void);
void set_verbose_mode(int enabled);
void set_music_dir(const char *dir);
void set_auto_off(int enabled);
int get_auto_off(void);

// Drive the lights through the PCA9685 PWM engine (see pwm_engine.h)
// instead of the 8 GPIO lines. Call after pwm_start().
void set_pwm_mode(int enabled);

#endif
