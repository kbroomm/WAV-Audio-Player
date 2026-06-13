#include <string.h>
#include "file_operations.h"
#include "uart.h"
#include "microSD_interface.h"
#include "gpio.h"


// Using a single SD card, so we use global vars to simplify logic.
static bool g_mounted = false;
static info_vbr_t g_vbr; // Global Volume Boot Record
static partition_entry_t g_partition; // Global Master Boot Record partition

static uint8_t g_write_buf[DEMO_FILE_BYTES]; // Global Write buffer
static uint8_t g_read_buf[DEMO_FILE_BYTES]; // Global read buffer

/**
 * Helper function that writes a log message to UART
 * 
 * @param msg    pointer to the null terminated string to output
 * 
 */
static void fs_log(const char *msg) {
    uart_write_string(msg);
}

/**
 * Helper function that writes a label and 32 bit hex value to UART
 * 
 * @param label    pointer to the label string printed before the value
 * 
 * @param value    32 bit value printed in hex
 * 
 */
static void fs_log_hex32(const char *label, uint32_t value) {
    fs_log(label);
    uart_write_hex32(value);
    fs_log("\r\n");
}

/**
 * Mounts the SD card and parses MBR and VBR into global partition and volume structs
 * 
 */
uint8_t fs_mount(void) {
    uint8_t result = fat32_mount(&g_vbr, &g_partition);
    g_mounted = (result == FAT32_SUCCESS);
    if (!g_mounted) {
        return FS_ERR_MOUNT;
    }
    return FS_OK;
}

/**
 * Clears the mounted flag and zeroes the global VBR and partition structs
 * 
 */
void fs_unmount(void) {
    g_mounted = false;

    memset(&g_vbr, 0, sizeof(g_vbr));
    memset(&g_partition, 0, sizeof(g_partition));

}

/**
 * Returns whether the filesystem is currently mounted
 * 
 */
bool fs_is_mounted(void) {
    return g_mounted;
}

/**
 * Returns a pointer to the global VBR struct if mounted, otherwise NULL
 * 
 */
const info_vbr_t *fs_get_vbr(void) {
    return g_mounted ? &g_vbr : 0;
}

/**
 * Calculates the PCM payload size of a WAV file from its total on-disk size
 * 
 * @param total_file_size    total file size in bytes including the WAV header
 * 
 */
uint32_t wav_pcm_size(uint32_t total_file_size) {
    if (total_file_size <= WAV_HEADER_SIZE) {
        return 0;
    }
    return total_file_size - WAV_HEADER_SIZE;
}


// le for little endian helpers

/**
 * Helper function that writes a 16 bit value to a buffer in little endian order
 * 
 * @param p    pointer to the destination buffer
 * 
 * @param v    16 bit value to write
 * 
 */
static void wav_put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)(v >> 8);
}

/**
 * Helper function that writes a 32 bit value to a buffer in little endian order
 * 
 * @param p    pointer to the destination buffer
 * 
 * @param v    32 bit value to write
 * 
 */
static void wav_put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

/**
 * Helper function that reads a 16 bit little endian value from a buffer
 * 
 * @param p    pointer to the source buffer
 * 
 */
static uint16_t wav_get_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

/**
 * Helper function that reads a 32 bit little endian value from a buffer
 * 
 * @param p    pointer to the source buffer
 * 
 */
static uint32_t wav_get_le32(const uint8_t *p) {
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8U)
        | ((uint32_t)p[2] << 16U)
        | ((uint32_t)p[3] << 24U);
}



/**
 * Builds a standard PCM WAV header in the passed buffer from the caller supplied
 * audio format parameters
 * 
 * @param hdr               pointer to the 44 byte header buffer to fill
 * 
 * @param pcm_bytes         size of the PCM data chunk in bytes
 * 
 * @param channels          number of audio channels
 * 
 * @param sample_rate       sample rate in Hz
 * 
 * @param bits_per_sample   bits per audio sample
 * 
 */
uint8_t wav_build_header(uint8_t *hdr, uint32_t pcm_bytes, uint16_t channels,
                         uint32_t sample_rate, uint16_t bits_per_sample) {
    uint32_t byte_rate = sample_rate * channels * ((uint32_t)bits_per_sample / 8U);
    uint16_t block_align = (uint16_t)(channels * (bits_per_sample / 8U));
    uint32_t riff_size = 36U + pcm_bytes;

    memcpy(hdr + 0, "RIFF", 4);
    wav_put_le32(hdr + 4, riff_size);
    memcpy(hdr + 8, "WAVE", 4);

    memcpy(hdr + 12, "fmt ", 4);
    wav_put_le32(hdr + 16, 16U);
    wav_put_le16(hdr + 20, 1U);
    wav_put_le16(hdr + 22, channels);
    wav_put_le32(hdr + 24, sample_rate);
    wav_put_le32(hdr + 28, byte_rate);
    wav_put_le16(hdr + 32, block_align);
    wav_put_le16(hdr + 34, bits_per_sample);

    memcpy(hdr + 36, "data", 4);
    wav_put_le32(hdr + 40, pcm_bytes);

    return FS_OK;
}

/**
 * Parses fmt and data chunks from a WAV header buffer and populates a wav_info_t struct.
 * Clamps the data chunk size to the bytes available in the file when needed
 * 
 * @param data        pointer to the header bytes to parse
 * 
 * @param size        number of header bytes available in data
 * 
 * @param file_size   total on-disk file size used to bound the data chunk
 * 
 * @param info        pointer to the struct populated with parsed WAV metadata
 * 
 */
uint8_t wav_parse_header(const uint8_t *data, uint32_t size, uint32_t file_size,
                         wav_info_t *info) {
    if (!data || !info) {
        return FS_ERR_WAV;
    }

    memset(info, 0, sizeof(*info));

    if (size < 12U) {
        return FS_ERR_WAV;
    }
    if (memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WAVE", 4) != 0) {
        return FS_ERR_WAV;
    }

    bool fmt_found = false;
    bool data_found = false;
    uint32_t offset = 12U;

    while (offset + 8U <= size) {
        const uint8_t *chunk_id = data + offset;
        uint32_t chunk_size = wav_get_le32(data + offset + 4U);

        if (memcmp(chunk_id, "fmt ", 4) == 0) {
            if (chunk_size < 16U || offset + 8U + 16U > size) {
                return FS_ERR_WAV;
            }
            if (wav_get_le16(data + offset + 8U) != WAV_FMT_PCM) {
                return FS_ERR_WAV;
            }
            info->channels = wav_get_le16(data + offset + 10U);
            info->sample_rate = wav_get_le32(data + offset + 12U);
            info->bits_per_sample = wav_get_le16(data + offset + 22U);
            fmt_found = true;
        } else if (memcmp(chunk_id, "data", 4) == 0) {
            info->data_offset = offset + 8U;
            info->pcm_bytes = chunk_size;
            data_found = true;
            break;
        }

        uint32_t advance = 8U + chunk_size;
        if (chunk_size & 1U) {
            advance++;
        }
        if (advance == 0U || offset + advance < offset) {
            return FS_ERR_WAV;
        }
        offset += advance;
    }

    if (!fmt_found || !data_found) {
        return FS_ERR_WAV;
    }

    if (file_size == 0U) {
        return FS_OK;
    }

    if (info->data_offset >= file_size) {
        return FS_ERR_WAV;
    }

    const uint32_t pcm_available = file_size - info->data_offset;
    if (info->pcm_bytes == WAV_DATA_CHUNK_UNKNOWN || info->pcm_bytes > pcm_available) {
        info->pcm_bytes = pcm_available;
    }

    if (info->pcm_bytes == 0U) {
        return FS_ERR_WAV;
    }

    return FS_OK;
}

/**
 * Builds a WAV header, prepends it to PCM data in the global write buffer,
 * and creates the file on the SD card
 * 
 * @param name              pointer to the filename
 * 
 * @param pcm               pointer to the PCM payload
 * 
 * @param pcm_bytes         size of the PCM payload in bytes
 * 
 * @param channels          number of audio channels
 * 
 * @param sample_rate       sample rate in Hz
 * 
 * @param bits_per_sample   bits per audio sample
 * 
 */
uint8_t fs_write_wav(const char *name, const uint8_t *pcm, uint32_t pcm_bytes,
                     uint16_t channels, uint32_t sample_rate, uint16_t bits_per_sample) {
    if (!g_mounted) {
        return FS_ERR_MOUNT;
    }
    if (pcm_bytes + WAV_HEADER_SIZE > DEMO_FILE_BYTES) {
        return FS_ERR_SIZE;
    }

    uint8_t hdr[WAV_HEADER_SIZE];
    if (wav_build_header(hdr, pcm_bytes, channels, sample_rate, bits_per_sample) != FS_OK) {
        return FS_ERR_WAV;
    }

    memcpy(g_write_buf, hdr, WAV_HEADER_SIZE);
    memcpy(g_write_buf + WAV_HEADER_SIZE, pcm, pcm_bytes);

    uint32_t total = WAV_HEADER_SIZE + pcm_bytes;
    fs_log("Create file\r\n");
    uint8_t result = fat32_create_file(&g_vbr, name, g_write_buf, total);
    if (result != FAT32_SUCCESS) {
        return result;
    }
    fs_log("file created\r\n");
    return FS_OK;
}

/**
 * Finds a WAV file on the SD card and initializes a file handle with its dir entry
 * and read cursor at offset zero
 * 
 * @param name    pointer to the filename to open
 * 
 * @param file    pointer to the file handle struct to populate
 * 
 */
uint8_t fs_open_wav(const char *name, fs_file_t *file) {
    if (!g_mounted) {
        return FS_ERR_MOUNT;
    }

    memset(file, 0, sizeof(*file));
    file->mounted = true;
    file->vbr = g_vbr;

    if (fat32_find_file(&g_vbr, name, &file->entry) != FAT32_SUCCESS) {
        return FS_ERR_NOT_FOUND;
    }
    if (file->entry.is_directory) {
        return FS_ERR_NOT_FOUND;
    }

    file->read_offset = 0;
    file->read_cursor.current_cluster = file->entry.first_cluster;
    file->read_cursor.file_pos = 0U;
    return FS_OK;
}

/**
 * Resets the read offset and cluster cursor on an open file handle
 * 
 * @param file      pointer to the open file handle
 * 
 * @param offset    byte offset into the file to seek to
 * 
 */
void fs_seek_wav(fs_file_t *file, uint32_t offset) {
    if (!file) {
        return;
    }

    file->read_offset = offset;
    file->read_cursor.current_cluster = file->entry.first_cluster;
    file->read_cursor.file_pos = 0U;
}

/**
 * Reads up to len bytes from an open WAV file at the current read offset and
 * advances the file cursor
 * 
 * @param file          pointer to the open file handle
 * 
 * @param buf           pointer to the destination buffer
 * 
 * @param len           maximum number of bytes to read
 * 
 * @param bytes_read    pointer to the value that stores the amount read
 * 
 */
uint8_t fs_read_wav(fs_file_t *file, uint8_t *buf, uint32_t len, uint32_t *bytes_read) {
    if (!file->mounted) {
        return FS_ERR_MOUNT;
    }

    uint8_t result = fat32_read_file_data(&file->vbr, file->entry.first_cluster,
                                          file->entry.file_size, file->read_offset,
                                          buf, len, bytes_read, &file->read_cursor);

    if (result != FAT32_SUCCESS) {
        return FS_ERR_READ;
    }

    file->read_offset += *bytes_read;
    return FS_OK;
}

/**
 * Opens a WAV file by name and reads its entire contents into a buffer
 * 
 * @param name          pointer to the filename
 * 
 * @param buf           pointer to the destination buffer
 * 
 * @param buf_size      size of the destination buffer in bytes
 * 
 * @param total_read    pointer to the value that stores the amount read
 * 
 */
uint8_t fs_read_wav_all(const char *name, uint8_t *buf, uint32_t buf_size, uint32_t *total_read) {
    fs_file_t file;
    uint8_t result = fs_open_wav(name, &file);

    if (result != FS_OK) {
        return result;
    }

    if (file.entry.file_size > buf_size) {
        return FS_ERR_SIZE;
    }
    result = fs_read_wav(&file, buf, file.entry.file_size, total_read);

    return result;
}

/**
 * Helper function that fills a PCM buffer with a repeating byte pattern for demo tests
 * 
 * @param pcm          pointer to the PCM buffer to fill
 * 
 * @param pcm_bytes    number of bytes to write
 * 
 */
static void fs_fill_demo_pcm(uint8_t *pcm, uint32_t pcm_bytes) {
    for (uint32_t i = 0; i < pcm_bytes; i++) {
        pcm[i] = (uint8_t)(i & 0xFFU);
    }
}

/**
 * Helper function that byte compares two buffers of equal length
 * 
 * @param a      pointer to the first buffer
 * 
 * @param b      pointer to the second buffer
 * 
 * @param len    number of bytes to compare
 * 
 */
static uint8_t fs_compare_buffers(const uint8_t *a, const uint8_t *b, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        if (a[i] != b[i]) {
            return FS_ERR_READ;
        }
    }
    return FS_OK;
}

/**
 * Demo test that mounts FAT32, writes a WAV file, reads it back, parses the header,
 * and compares the round-trip data. Flashes LEDs and logs progress over UART
 * 
 */
void wav_file_demo_test(void) {
    uint16_t led_green = PIN('D', 12);
    uint16_t led_red = PIN('D', 14);
    uint32_t bytes_read = 0;
    wav_info_t wav_info = {0};

    fs_log("=== WAV file demo start ===\r\n");

    if (fs_mount() != FS_OK) {
        fs_log("mount failed\r\n");
        flash_led(led_red);
        return;
    }
    fs_log("FAT32 mounted\r\n");
    fs_log_hex32("sectors per cluster: ", g_vbr.sectors_per_cluster);

    fs_fill_demo_pcm(g_write_buf + WAV_HEADER_SIZE, DEMO_PCM_BYTES);
    fs_log("PCM filled\r\n");
    uint8_t result = fs_write_wav(DEMO_WAV_NAME, g_write_buf + WAV_HEADER_SIZE, DEMO_PCM_BYTES, 1U, 8000U, 16U);
    if (result != FS_OK) {
        fs_log("write failed\r\n");
        flash_led(led_red);
        fs_log_hex32("result: ", (uint32_t)result);
        return;
    }
    fs_log("WAV written: ");
    fs_log(DEMO_WAV_NAME);
    fs_log("\r\n");

    if (fs_read_wav_all(DEMO_WAV_NAME, g_read_buf, DEMO_FILE_BYTES, &bytes_read) != FS_OK) {
        fs_log("read failed\r\n");
        flash_led(led_red);
        return;
    }

    fs_log_hex32("bytes read: ", bytes_read);

    if (bytes_read != DEMO_FILE_BYTES) {
        fs_log("size mismatch after read\r\n");
        flash_led(led_red);
        return;
    }

    if (wav_parse_header(g_read_buf, bytes_read, bytes_read, &wav_info) != FS_OK) {
        fs_log("wav header parse failed\r\n");
        flash_led(led_red);
        return;
    }

    fs_log_hex32("pcm bytes: ", wav_info.pcm_bytes);
    fs_log_hex32("sample rate: ", wav_info.sample_rate);

    if (wav_info.pcm_bytes != DEMO_PCM_BYTES) {
        fs_log("pcm size mismatch\r\n");
        flash_led(led_red);
        return;
    }

    if (fs_compare_buffers(g_write_buf, g_read_buf, DEMO_FILE_BYTES) != FS_OK) {
        fs_log("data compare failed\r\n");
        flash_led(led_red);
        return;
    }

    fs_log("round-trip compare OK\r\n");
    fs_log("=== WAV file demo pass ===\r\n");
    flash_led(led_green);
}

/**
 * Test that mounts FAT32 and reads an existing demo WAV file, then validates
 * the header and compares against expected PCM data
 * 
 */
void wav_read_test(void){

    uint16_t led_green = PIN('D', 12);
    uint16_t led_red = PIN('D', 14);
    uint32_t bytes_read = 0;
    wav_info_t wav_info = {0};

    if (fs_mount() != FS_OK) {
        fs_log("mount failed\r\n");
        flash_led(led_red);
        return;
    }
    fs_log("FAT32 mounted\r\n");
    fs_log_hex32("sectors per cluster: ", g_vbr.sectors_per_cluster);

    fs_fill_demo_pcm(g_write_buf + WAV_HEADER_SIZE, DEMO_PCM_BYTES);
    fs_log("PCM filled\r\n");

    
    if (fs_read_wav_all(DEMO_WAV_NAME, g_read_buf, DEMO_FILE_BYTES, &bytes_read) != FS_OK) {
        fs_log("read failed\r\n");
        flash_led(led_red);
        return;
    }

    fs_log_hex32("bytes read: ", bytes_read);

    if (bytes_read != DEMO_FILE_BYTES) {
        fs_log("size mismatch after read\r\n");
        flash_led(led_red);
        return;
    }

    if (wav_parse_header(g_read_buf, bytes_read, bytes_read, &wav_info) != FS_OK) {
        fs_log("wav header parse failed\r\n");
        flash_led(led_red);
        return;
    }

    fs_log_hex32("pcm bytes: ", wav_info.pcm_bytes);
    fs_log_hex32("sample rate: ", wav_info.sample_rate);

    if (wav_info.pcm_bytes != DEMO_PCM_BYTES) {
        fs_log("pcm size mismatch\r\n");
        flash_led(led_red);
        return;
    }

    if (fs_compare_buffers(g_write_buf, g_read_buf, DEMO_FILE_BYTES) != FS_OK) {
        fs_log("data compare failed\r\n");
        flash_led(led_red);
        return;
    }

    fs_log("round-trip compare OK\r\n");
    fs_log("=== Read success ===\r\n");
    flash_led(led_green);



}