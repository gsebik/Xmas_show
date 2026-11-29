#ifndef AUDIO_CLOCK_H
#define AUDIO_CLOCK_H

#include <stdint.h>

// Show time derived from the audio actually played, not from when a thread
// happened to start. The audio thread reports how many frames it has written
// and how many are still buffered; the difference is what the DAC is playing
// now.
//
// Returns -1 until audio has started, so a caller can wait at frame 0 instead
// of drifting ahead of the music.

void   audio_clock_reset(void);
void   audio_clock_update(int64_t frames_written, int64_t delay_frames, int rate);
double audio_playback_ms(void);

#endif
