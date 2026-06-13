#ifndef AUDIO_PLAYBACK_H
#define AUDIO_PLAYBACK_H

#include <stdbool.h>
#include <stdint.h>

#define AUDIO_OK 0
#define AUDIO_ERR_OPEN 1
#define AUDIO_ERR_WAV 2
#define AUDIO_ERR_FORMAT 3
#define AUDIO_ERR_I2S 4
#define AUDIO_ERR_WAV_HEADER 5

void audio_init(void);
uint8_t audio_play(const char *path);
void audio_refill_idle_buffer(void);
bool audio_is_playing(void);
void audio_stop(void);

#endif
