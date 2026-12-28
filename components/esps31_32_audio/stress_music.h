#pragma once

#include <stddef.h>
#include <stdint.h>

/* Single playback task, 16 kHz. The score loops without reopening I2S. */
void stress_music_start(void);
void stress_music_render(int16_t *stereo, size_t frames);
