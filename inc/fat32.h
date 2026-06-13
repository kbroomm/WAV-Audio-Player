#ifndef FAT32_H
#define FAT32_H

#include <stdbool.h>
#include <inttypes.h>

#define MBR_ERR_INVALID_SIGNATURE 0
#define MBR_VALID_SIGNATURE 1

#define VBR_ERR_INVALID_SIGNATURE 0
#define VBR_VALID_SIGNATURE 1

#define FAT32_READ_ENTRY_ERR 0
#define FAT32_READ_SUCCESS 1
#define FAT32_CORRUPTED_CLUSTER_ERR 2
#define FAT32_CLUSTER_MAP_SUCCESS 3
#define FAT32_DIR_END 4
#define FAT32_SUCCESS 5
#define FAT32_DEL_ENTRY 6
#define FAT32_NO_FREE_CLUSTER 7
#define FAT32_EMPTY_CHAIN_ERR 8
#define FAT32_NULL_CHAIN_HEAD_ERR 9
#define FAT32_WRITE_ENTRY_ERR 10
#define FAT32_MOUNT_SD_ERR 11
#define FAT32_MOUNT_MBR_ERR 12
#define FAT32_MOUNT_VBR_ERR 13
#define FAT32_FILE_NOT_FOUND 14
#define FAT32_DIR_FULL 15
#define FAT32_READ_FILE_ERR 16
#define FAT32_WRITE_FILE_ERR 17
#define FAT32_CREATE_FILE_ERR 18
#define FAT32_INVALID_PARAM 19
#define FAT32_CORRUPT_LEN_ERR 20
#define FAT32_FILE_OUTSIDE_DATA_RGN_ERR 21
#define FAT32_NEW_DIR_CLSTR_ERR 22
#define FAT32_MULTI_WRTIE_ERR 23
#define FAT32_READ_SECTOR_ERR 24

#define FAT_EOF_MIN 0x0FFFFFF8
#define FAT_EOF_MAX 0x0FFFFFFF
#define FAT_BAD_CLUSTER 0x0FFFFFF7
#define FAT_UNALLOCATED_CLUSTER 0x00000000

#define FAT32_NO_FAT_COPY_ERR 101
#define FAT32_UNEXPECTED_AMOUNT_OF_FATS_ERR 102

#define ATTR_READ_ONLY  0x01
#define ATTR_HIDDEN     0x02
#define ATTR_SYSTEM     0x04
#define ATTR_VOLUME_ID  0x08
#define ATTR_DIRECTORY  0x10
#define ATTR_ARCHIVE    0x20
#define ATTR_LONG_NAME  0x0F

#define END_OF_DIR 0x00
#define DEL_ENTRY 0xE5
#define IS_DIRECTORY 0x2E

#define FIRST_VALID_FAT_ENTRY 2
#define NUM_FAT_WRITE_RETRY 5

#define MAX_SECTOR_BYTES 512

static inline bool check_eof(uint32_t cluster){return (cluster >= FAT_EOF_MIN) && (cluster <= FAT_EOF_MAX);}

typedef struct __attribute__ ((packed)){
    uint8_t boot_flag;
    uint8_t chs_start[3];
    uint8_t partition_type;
    uint8_t chs_end[3];
    uint32_t vbr_start;
    uint32_t sector_count;
}partition_entry_t;

typedef struct __attribute__ ((packed)){
    uint16_t bytes_per_sector;
    uint8_t sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t num_fats;
    uint32_t sectors_per_fat;
    uint32_t root_dir_cluster;
    uint32_t fat1_sector;
    uint32_t fat2_sector;
    uint32_t data_sector;
}info_vbr_t;

typedef struct{
    char filename[12];
    char long_filename [256];
    uint8_t attributes;
    uint32_t first_cluster;
    uint32_t file_size;
    bool is_directory;
    bool is_valid;
    bool has_long_name;
}fat32_dir_entry_t;

typedef struct {
    uint32_t sector_lba;
    uint16_t entry_index;
} fat32_dir_slot_t;

typedef struct {
    uint32_t current_cluster;
    uint32_t file_pos;
} fat32_write_cursor_t;

uint8_t parse_mbr (uint8_t * sector_0, partition_entry_t * partition);
uint8_t parse_vbr (uint8_t * vbr, info_vbr_t * vbr_info, uint32_t vbr_lba);
uint8_t fat32_mount(info_vbr_t *vbr, partition_entry_t *partition);
uint32_t fat32_bytes_per_cluster(const info_vbr_t *vbr);
uint32_t fat32_clusters_for_size(const info_vbr_t *vbr, uint32_t size);
void fat32_name_to_83(const char *name, char out83[11]);
bool fat32_name_matches(const char *name, const fat32_dir_entry_t *entry);
uint8_t fat32_follow_cluster_chain (uint32_t cluster_head, info_vbr_t * vbr, uint32_t * chain, uint32_t * chain_length);
uint8_t fat32_read_entry (info_vbr_t * vbr, uint32_t cluster, uint32_t * next_cluster);
uint32_t fat32_find_sector_from_cluster(uint32_t cluster, info_vbr_t * vbr);
uint8_t fat32_read_root_dir (info_vbr_t * vbr, fat32_dir_entry_t * entries, uint32_t max_entries, uint32_t * num_entries);
uint8_t fat32_find_file(const info_vbr_t *vbr, const char *name, fat32_dir_entry_t *entry_out);
uint8_t fat32_find_file_slot(info_vbr_t *vbr, const char *name, fat32_dir_entry_t *entry_out, fat32_dir_slot_t *slot_out);
uint8_t fat32_read_file_data(info_vbr_t *vbr, uint32_t first_cluster, uint32_t file_size,
                             uint32_t offset, uint8_t *buf, uint32_t len,
                             uint32_t *bytes_read_out,
                             fat32_write_cursor_t *cursor);

uint8_t fat32_write_file_data(info_vbr_t *vbr, uint32_t first_cluster, uint32_t file_size,
                              uint32_t offset, const uint8_t *buf, uint32_t len,
                              uint32_t *bytes_written_out,
                              fat32_write_cursor_t *cursor);
uint8_t fat32_write_fat_entry(info_vbr_t * vbr, uint32_t cluster_index, uint32_t fat_value);
uint8_t fat32_find_free_cluster(info_vbr_t * vbr, uint32_t * free_cluster_out);
uint8_t fat32_allocate_chain(info_vbr_t * vbr, uint32_t num_clusters, uint32_t * first_cluster_out);
uint8_t fat32_free_chain(info_vbr_t *vbr, uint32_t cluster_head);
uint8_t fat32_zero_cluster(info_vbr_t *vbr, uint32_t cluster);
uint8_t fat32_write_file(info_vbr_t *vbr, const uint8_t *data, uint32_t size, uint32_t *first_cluster_out);
uint8_t fat32_find_free_dir_slot(info_vbr_t *vbr, fat32_dir_slot_t *slot_out);
uint8_t fat32_write_dir_entry(info_vbr_t *vbr, const fat32_dir_slot_t *slot,
                              const char name83[11], uint32_t first_cluster, uint32_t file_size);
uint8_t fat32_create_file(info_vbr_t *vbr, const char *name, const uint8_t *data, uint32_t size);
uint8_t fat32_find_in_dir(info_vbr_t *vbr, const char *name, fat32_dir_entry_t *entry_out,
                        fat32_dir_slot_t *slot_out, uint32_t dir_cluster);
uint8_t fat32_delete_file(info_vbr_t * vbr, const char * name);
void cluster_read_entry_test();
void follow_cluster_chain_test ();
void read_root_dir_test();

#endif
