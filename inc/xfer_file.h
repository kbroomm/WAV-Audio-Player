#ifndef XFER_FILE_H
#define XFER_FILE_H

#include <stdbool.h>
#include <inttypes.h>
#include "fat32.h"

uint8_t xfer_put_begin(info_vbr_t *vbr, const char *name, uint32_t size);
uint8_t xfer_put_chunk(info_vbr_t *vbr, const uint8_t *buf, uint32_t len, uint32_t *bytes_written_out);
uint8_t xfer_put_end(info_vbr_t *vbr);
void xfer_abort(info_vbr_t *vbr);
bool xfer_is_active(void);

uint8_t xfer_get_begin(info_vbr_t *vbr, const char *name, fat32_dir_entry_t *entry_out);
uint8_t xfer_get_chunk(info_vbr_t *vbr, const fat32_dir_entry_t *entry, uint32_t offset,
                       uint8_t *buf, uint32_t len, uint32_t *bytes_read_out);

#endif
