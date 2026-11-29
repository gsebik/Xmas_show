#ifndef PLAYER_H
#define PLAYER_H

#include <stdint.h>
#include <signal.h>
#include "audio_clock.h"

// Global stop flag - set by signal handler in main.c
extern volatile sig_atomic_t stop_requested;

void play_song(const char *base_name);
void reset_runtime_state(void);
void set_verbose_mode(int enabled);
void set_music_dir(const char *dir);

// Explicit files, overriding the <song>.mp3/.cls2/.txt lookup. Paths may be
// absolute or relative to the music directory. Empty string clears.
void set_audio_file(const char *path);
void set_show_file(const char *path);
void set_rig_file(const char *path);
void set_auto_off(int enabled);
int get_auto_off(void);

// Drive the lights through the PCA9685 PWM engine (see pwm_engine.h)
// instead of the 8 GPIO lines. Call after pwm_start().
void set_pwm_mode(int enabled);

// Show time from the audio actually played, in ms (-1 before playback).
double audio_playback_ms(void);

#endif
