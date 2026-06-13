#include <stdbool.h>
#include <string.h>
#include "audio_playback.h"
#include "file_operations.h"
#include "gpio.h"
#include "i2s.h"
#include "uart.h"

#define PCM_BYTES_PER_HALF (I2S_BUF_SAMPLES * 4U)

typedef struct {
    volatile bool active;
    fs_file_t file;
    wav_info_t wav;
    uint32_t pcm_remaining;
    uint8_t tail_buffers;
} audio_state_t;

static audio_state_t g_audio = {0};
static uint8_t g_pcm_staging[PCM_BYTES_PER_HALF];

/**
 * Configures I2S sample rate and data format from parsed WAV metadata.
 * Currently accepts only 16 bit PCM
 * 
 * @param info    pointer to parsed WAV format information
 * 
 */
static uint8_t audio_configure(const wav_info_t *info) {

    if (info->bits_per_sample != 16U) { // info->channels != 1U || 
        return AUDIO_ERR_FORMAT;
    }

    if (i2s_set_sample_rate(info->sample_rate) != I2S_SUCCESS) {
        return AUDIO_ERR_I2S;
    }

    if (i2s_set_data_format(16U) != I2S_SUCCESS) {
        return AUDIO_ERR_I2S;
    }

    return AUDIO_OK;
}

/**
 * Reads PCM from the open WAV file into a staging buffer, converts it to I2S frames,
 * and fills the passed DMA buffer. Optionally counts down tail silence buffers after EOF
 * 
 * @param dma_buf           pointer to the I2S DMA buffer to fill
 * 
 * @param count_eof_tail    when true, decrements the post-EOF tail buffer counter
 * 
 */
static void audio_refill_buffer(uint32_t *dma_buf, bool count_eof_tail) {



    uint32_t bytes_read = 0;
    uint32_t to_read = PCM_BYTES_PER_HALF;


    if (!g_audio.active) {
        gpio_write(PIN('D', 15), true);
        i2s_disable_irq();
        audio_stop();
        return;
    }
    //uart_write_string("After Active\r\n");
    uint32_t sector_misalign = g_audio.file.read_offset % g_audio.file.vbr.bytes_per_sector;
    if (sector_misalign != 0U && sector_misalign < to_read) {
        to_read -= sector_misalign;
    }

    if (g_audio.pcm_remaining < to_read) {
        to_read = g_audio.pcm_remaining;
    }

    if (to_read > 0U) {
        if (fs_read_wav(&g_audio.file, g_pcm_staging, to_read, &bytes_read) != FS_OK) {
            audio_stop();
            return;
        }

        if (bytes_read == 0U) {
            /* Physical EOF: file data exhausted before header pcm_bytes counted down */
            g_audio.pcm_remaining = 0U;
            memset(dma_buf, 0, I2S_BUF_SAMPLES * sizeof(uint32_t));
        } else {
            if (bytes_read > g_audio.pcm_remaining) {
                audio_stop();
                return;
            }

            g_audio.pcm_remaining -= bytes_read;

            if (!g_audio.wav.bits_per_sample || !g_audio.wav.channels)
            {
                audio_stop();
                return;
            }

            if (i2s_pcm_to_buf(g_pcm_staging, bytes_read, dma_buf, (uint8_t)g_audio.wav.bits_per_sample) != I2S_SUCCESS) {
                audio_stop();
                return;
            }

            uint32_t bytes_per_sample = (uint32_t)g_audio.wav.bits_per_sample / (2U * g_audio.wav.channels);
            if (!bytes_per_sample)
            {
                audio_stop();
                return;
            }
            const uint32_t samples_filled = bytes_read / bytes_per_sample;
            if (samples_filled < I2S_BUF_SAMPLES) {
                memset(dma_buf + samples_filled, 0,
                       (I2S_BUF_SAMPLES - samples_filled) * sizeof(uint32_t));
            }
        }
    } else {
        memset(dma_buf, 0, I2S_BUF_SAMPLES * sizeof(uint32_t));
    }

    if (count_eof_tail && g_audio.pcm_remaining == 0U) {
        if (g_audio.tail_buffers == 0U) {
            g_audio.tail_buffers = 2U;
        }

        if (g_audio.tail_buffers > 0U) {
            g_audio.tail_buffers--;
            if (g_audio.tail_buffers == 0U) {
                g_audio.active = false;
            }
        }
    }
}

/**
 * Clears playback state and initializes the I2S peripheral
 * 
 */
void audio_init(void) {
    memset(&g_audio, 0, sizeof(g_audio));
    i2s_init();
}

/**
 * Opens a WAV file, parses its header, configures I2S, prefills both DMA buffers,
 * and starts I2S DMA transmit
 * 
 * @param path    pointer to the WAV filename on the SD card
 * 
 */
uint8_t audio_play(const char *path) {

    uint8_t hdr[WAV_HEADER_SCAN_MAX];
    uint32_t bytes_read = 0;
    uint32_t scan_len = 0;

    audio_stop();

    if (fs_open_wav(path, &g_audio.file) != FS_OK) {
        return AUDIO_ERR_OPEN;
    }

    scan_len = g_audio.file.entry.file_size;
    if (scan_len > WAV_HEADER_SCAN_MAX) {
        scan_len = WAV_HEADER_SCAN_MAX;
    }
    if (scan_len < WAV_HEADER_SIZE) {
        return AUDIO_ERR_OPEN;
    }

    if (fs_read_wav(&g_audio.file, hdr, scan_len, &bytes_read) != FS_OK) {
        return AUDIO_ERR_OPEN;
    }

    if (bytes_read < WAV_HEADER_SIZE) {
        return AUDIO_ERR_OPEN;
    }

    if (wav_parse_header(hdr, bytes_read, g_audio.file.entry.file_size,
                         &g_audio.wav) != FS_OK) {
        return AUDIO_ERR_WAV;
    }

    if (g_audio.wav.data_offset + g_audio.wav.pcm_bytes > g_audio.file.entry.file_size) {
        return AUDIO_ERR_WAV_HEADER;
    }

    fs_seek_wav(&g_audio.file, g_audio.wav.data_offset);

    uint8_t result = audio_configure(&g_audio.wav);
    if (result != AUDIO_OK) {
        return result;
    }

    g_audio.pcm_remaining = g_audio.wav.pcm_bytes;
    g_audio.tail_buffers = 0U;
    g_audio.active = true;

    audio_refill_buffer(i2s_dma_buffer(0U), false);
    audio_refill_buffer(i2s_dma_buffer(1U), false);

    i2s_tx_dma_start();
    return AUDIO_OK;
}

/**
 * Refills the idle I2S DMA buffer after a transfer complete interrupt.
 * Called from the I2S DMA handler path via polling
 * 
 */
void audio_refill_idle_buffer(void) {
    audio_refill_buffer((uint32_t *)i2s_get_idle_buffer(), true);
}

/**
 * Returns whether audio playback is currently active
 * 
 */
bool audio_is_playing(void) {
    return (bool)g_audio.active;
}

/**
 * Stops I2S DMA transmit and clears all playback state
 * 
 */
void audio_stop(void) {
    i2s_tx_dma_stop();
    memset(&g_audio, 0, sizeof(g_audio));
}
