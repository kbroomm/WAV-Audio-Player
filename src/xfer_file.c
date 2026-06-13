#include <string.h>
#include "xfer_file.h"
#include "fat32.h"

typedef struct {
    bool active;
    fat32_dir_slot_t slot;
    char name83[11];
    uint32_t total_size;
    uint32_t bytes_written;
    uint32_t first_cluster;
    fat32_write_cursor_t write_cursor;
    bool had_existing;
    uint32_t old_first_cluster;
} xfer_put_state_t;

static xfer_put_state_t g_put_state;

/**
 * Begins a streaming file upload by locating or allocating a dir slot and
 * allocating a FAT cluster chain for the expected file size
 * 
 * @param vbr     pointer to the VBR information struct
 * 
 * @param name    pointer to the filename
 * 
 * @param size    total file size in bytes to be written
 * 
 */
uint8_t xfer_put_begin(info_vbr_t *vbr, const char *name, uint32_t size) {
    if (!vbr || !name || g_put_state.active) {
        return FAT32_INVALID_PARAM;
    }

    fat32_dir_entry_t existing = {0};
    fat32_dir_slot_t slot = {0};
    uint8_t result = fat32_find_file_slot(vbr, name, &existing, &slot);
    bool had_existing = false;

    if (result == FAT32_SUCCESS) {
        had_existing = true;
    } else if (result == FAT32_FILE_NOT_FOUND) {
        result = fat32_find_free_dir_slot(vbr, &slot);
        if (result != FAT32_SUCCESS) {
            return result;
        }
    } else {
        return result;
    }

    uint32_t first_cluster = 0;
    if (size > 0U) {
        uint32_t clusters = fat32_clusters_for_size(vbr, size);
        result = fat32_allocate_chain(vbr, clusters, &first_cluster);
        if (result != FAT32_SUCCESS) {
            return result;
        }
    }

    memset(&g_put_state, 0, sizeof(g_put_state));
    g_put_state.active = true;
    g_put_state.slot = slot;
    g_put_state.total_size = size;
    g_put_state.first_cluster = first_cluster;
    g_put_state.write_cursor.current_cluster = first_cluster;
    g_put_state.write_cursor.file_pos = 0U;
    g_put_state.had_existing = had_existing;
    g_put_state.old_first_cluster = existing.first_cluster;
    fat32_name_to_83(name, g_put_state.name83);
    return FAT32_SUCCESS;
}

/**
 * Writes the next chunk of data into the active upload at the current byte offset.
 * Clamps the write to the remaining expected file size
 * 
 * @param vbr                  pointer to the VBR information struct
 * 
 * @param buf                  pointer to the chunk data to write
 * 
 * @param len                  number of bytes offered in buf
 * 
 * @param bytes_written_out    pointer to the value that stores the amount written
 * 
 */
uint8_t xfer_put_chunk(info_vbr_t *vbr, const uint8_t *buf, uint32_t len, uint32_t *bytes_written_out) {
    if (!vbr || !buf || !bytes_written_out || !g_put_state.active) {
        return FAT32_INVALID_PARAM;
    }

    *bytes_written_out = 0;
    if (len == 0U) {
        return FAT32_SUCCESS;
    }

    const uint32_t remaining = g_put_state.total_size - g_put_state.bytes_written;
    const uint32_t to_write = (len < remaining) ? len : remaining;
    if (to_write == 0U) {
        return FAT32_SUCCESS;
    }

    uint32_t bytes_written = 0;
    uint8_t result = fat32_write_file_data(vbr, g_put_state.first_cluster, g_put_state.total_size,
                                           g_put_state.bytes_written, buf, to_write, &bytes_written,
                                           &g_put_state.write_cursor);
    if (result != FAT32_SUCCESS) {
        return result;
    }
    if (bytes_written != to_write) {
        return FAT32_WRITE_FILE_ERR;
    }

    g_put_state.bytes_written += bytes_written;
    *bytes_written_out = bytes_written;
    return FAT32_SUCCESS;
}

/**
 * Finalizes an active upload by writing the dir entry, freeing any replaced file
 * cluster chain, and clearing transfer state
 * 
 * @param vbr    pointer to the VBR information struct
 * 
 */
uint8_t xfer_put_end(info_vbr_t *vbr) {
    if (!vbr || !g_put_state.active) {
        return FAT32_INVALID_PARAM;
    }
    if (g_put_state.bytes_written != g_put_state.total_size) {
        return FAT32_CORRUPT_LEN_ERR;
    }

    uint8_t result = fat32_write_dir_entry(vbr, &g_put_state.slot, g_put_state.name83,
                                           g_put_state.first_cluster, g_put_state.total_size);
    if (result != FAT32_SUCCESS) {
        return result;
    }

    if (g_put_state.had_existing && g_put_state.old_first_cluster >= FIRST_VALID_FAT_ENTRY &&
        g_put_state.old_first_cluster != g_put_state.first_cluster) {
        (void)fat32_free_chain(vbr, g_put_state.old_first_cluster);
    }

    memset(&g_put_state, 0, sizeof(g_put_state));
    return FAT32_SUCCESS;
}

/**
 * Aborts an active upload by freeing the allocated cluster chain and clearing state
 * 
 * @param vbr    pointer to the VBR information struct
 * 
 */
void xfer_abort(info_vbr_t *vbr) {
    if (!vbr || !g_put_state.active) {
        return;
    }

    if (g_put_state.first_cluster >= FIRST_VALID_FAT_ENTRY) {
        (void)fat32_free_chain(vbr, g_put_state.first_cluster);
    }
    memset(&g_put_state, 0, sizeof(g_put_state));
}

/**
 * Returns whether a file upload is currently in progress
 * 
 */
bool xfer_is_active(void) {
    return g_put_state.active;
}

/**
 * Looks up a file by name and returns its dir entry for a download transfer
 * 
 * @param vbr          pointer to the VBR information struct
 * 
 * @param name         pointer to the filename
 * 
 * @param entry_out    pointer to the dir entry struct populated on success
 * 
 */
uint8_t xfer_get_begin(info_vbr_t *vbr, const char *name, fat32_dir_entry_t *entry_out) {
    if (!vbr || !name || !entry_out) {
        return FAT32_INVALID_PARAM;
    }
    return fat32_find_file(vbr, name, entry_out);
}

/**
 * Reads a chunk of file data at offset from an existing dir entry
 * 
 * @param vbr               pointer to the VBR information struct
 * 
 * @param entry             pointer to the file dir entry
 * 
 * @param offset            byte offset into the file to read from
 * 
 * @param buf               pointer to the destination buffer
 * 
 * @param len               maximum number of bytes to read
 * 
 * @param bytes_read_out    pointer to the value that stores the amount read
 * 
 */
uint8_t xfer_get_chunk(info_vbr_t *vbr, const fat32_dir_entry_t *entry, uint32_t offset,
                       uint8_t *buf, uint32_t len, uint32_t *bytes_read_out) {
    if (!vbr || !entry || !buf || !bytes_read_out) {
        return FAT32_INVALID_PARAM;
    }
    return fat32_read_file_data(vbr, entry->first_cluster, entry->file_size, offset, buf, len, bytes_read_out
                                ,NULL);
}
