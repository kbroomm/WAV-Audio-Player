#ifndef FILE_OPERATIONS_H
#define FILE_OPERATIONS_H

#include <stdint.h>
#include <stdbool.h>
#include "fat32.h"

#define FS_OK 0
#define FS_ERR_MOUNT 1
#define FS_ERR_NOT_FOUND 2
#define FS_ERR_READ 3
#define FS_ERR_WRITE 4
#define FS_ERR_WAV 5
#define FS_ERR_SIZE 6

#define WAV_HEADER_SIZE 44U
#define WAV_HEADER_SCAN_MAX 512U
#define WAV_FMT_PCM 1U
#define WAV_DATA_CHUNK_UNKNOWN 0xFFFFFFFFU
#define DEMO_WAV_NAME "TEST.WAV"
#define DEMO_PCM_BYTES 512U
#define DEMO_FILE_BYTES (WAV_HEADER_SIZE + DEMO_PCM_BYTES)

typedef struct {
    uint16_t channels;
    uint32_t sample_rate;
    uint16_t bits_per_sample;
    uint32_t pcm_bytes;
    uint32_t data_offset;
} wav_info_t;

typedef struct {
    bool mounted;
    info_vbr_t vbr;
    partition_entry_t partition;
    fat32_dir_entry_t entry;
    uint32_t read_offset;
    fat32_write_cursor_t read_cursor;
} fs_file_t;

uint8_t fs_mount(void);
void fs_unmount(void);
bool fs_is_mounted(void);
const info_vbr_t *fs_get_vbr(void);

uint32_t wav_pcm_size(uint32_t total_file_size);
uint8_t wav_build_header(uint8_t *hdr, uint32_t pcm_bytes, uint16_t channels,
                         uint32_t sample_rate, uint16_t bits_per_sample);
uint8_t wav_parse_header(const uint8_t *data, uint32_t size, uint32_t file_size,
                         wav_info_t *info);

uint8_t fs_write_wav(const char *name, const uint8_t *pcm, uint32_t pcm_bytes,
                     uint16_t channels, uint32_t sample_rate, uint16_t bits_per_sample);
uint8_t fs_open_wav(const char *name, fs_file_t *file);
void fs_seek_wav(fs_file_t *file, uint32_t offset);
uint8_t fs_read_wav(fs_file_t *file, uint8_t *buf, uint32_t len, uint32_t *bytes_read);
uint8_t fs_read_wav_all(const char *name, uint8_t *buf, uint32_t buf_size, uint32_t *total_read);

void wav_file_demo_test(void);
void wav_read_test();
#endif
