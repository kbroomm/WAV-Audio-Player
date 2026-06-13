#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>


#include "fat32.h"
#include "microSD_interface.h"
#include "gpio.h"
#include "uart.h"




static uint8_t g_fat32_sector_buf[MAX_SECTOR_BYTES];
static uint8_t g_fat1_cache_buf[MAX_SECTOR_BYTES];
static char g_lfn_buf[256];
static fat32_dir_entry_t g_dir_scratch;
static uint32_t g_cluster_hint = FIRST_VALID_FAT_ENTRY;
static uint32_t g_fat1_cache_lba = UINT32_MAX;


/**
 * Clear the fat1 cache by setting the cache lba to outside the valid region
 */
static void fat32_fat1_cache_invalidate(void) {
    g_fat1_cache_lba = UINT32_MAX;
}




/**
 * Ensures the fat1 cache contains the requested LBA
 * 
 * Checks whether the cache already contains the LBA, if not reads it from the sd 
 * and writes it to the cache buffer and copies the cache LBA
 * 
 * @param vbr        pointer to the Volume Boot Record struct
 * 
 * @param fat1_lba   logical block address of the fat1 sector to cache
 * 
 */
static uint8_t fat32_fat1_cache_ensure(info_vbr_t *vbr, uint32_t fat1_lba) {
    if (!vbr) {
        return FAT32_INVALID_PARAM;
    }
    if (g_fat1_cache_lba == fat1_lba) {
        return FAT32_SUCCESS;
    }
    if (sd_read_sector(fat1_lba, g_fat1_cache_buf) != SD_OK) {
        return FAT32_READ_ENTRY_ERR;
    }
    g_fat1_cache_lba = fat1_lba;
    return FAT32_SUCCESS;
}




/**
 * Parses the master boot record at sector 0, and writes SD information to the
 * partition struct
 * 
 * @param sector_0   pointer to the start of an array which contains sector 0 data
 * 
 * @param partition  pointer to the partition struct which contains information
 *                   parsed from the master boot record (MBR)
 */
uint8_t parse_mbr (uint8_t * sector_0, partition_entry_t * partition){

    if (sector_0[510] != 0x55 || sector_0[511] != 0xAA)
    {
        return MBR_ERR_INVALID_SIGNATURE;
    }
    // The starting point for our partition table is at 0x1BE
    uint8_t * table_start = &sector_0[0x1BE];

    partition -> boot_flag = table_start[0]; // 0th byte
    partition -> partition_type = table_start[4]; // 4th byte


    //LBA is stored little endian in bytes 8-11
    partition -> vbr_start = ((uint32_t)table_start[8]
                            |(uint32_t)table_start[9]<<8
                            |(uint32_t)table_start[10]<<16
                            |(uint32_t)table_start[11]<<24
                            );


    //sector_count is stored little endian in bytes 12-15
    partition -> sector_count = ((uint32_t)table_start[12]
                            |(uint32_t)table_start[13]<<8
                            |(uint32_t)table_start[14]<<16
                            |(uint32_t)table_start[15]<<24
                            );


    return MBR_VALID_SIGNATURE;
}




/**
 * Propagates the info_vbr_t struct with information parsed from the 
 * Volume Boot Record (VBR)
 * 
 * @param vbr        pointer to the start of an array containing the sector data
 *                   for the Volume Boot Record
 * 
 * @param vbr_info   pointer to an info_vbr_t struct which stores info parsed
 *                   from the VBR
 * 
 * @param vbr_lba    Logical Byte Address for the VBR
 *
 */       
uint8_t parse_vbr (uint8_t * vbr, info_vbr_t * vbr_info, uint32_t vbr_lba){

    if (vbr[510] != 0x55 || vbr[511] != 0xAA)
    {
        return VBR_ERR_INVALID_SIGNATURE;
    }    

    vbr_info -> num_fats = vbr[0x10];

    // All multi byte values are stored little endian
    vbr_info -> bytes_per_sector = (uint16_t)((uint16_t)vbr[0x0B]
                                   |(uint16_t)vbr[0x0C]<<8
                                   );

    
    vbr_info -> sectors_per_cluster = vbr[0x0D];

    vbr_info -> reserved_sectors = (uint16_t)((uint16_t)vbr[0x0E]
                                   |(uint16_t)vbr[0x0F]<<8
                                   );

    vbr_info -> sectors_per_fat = ((uint32_t)vbr[0x24]
                            |(uint32_t)vbr[0x25]<<8
                            |(uint32_t)vbr[0x26]<<16
                            |(uint32_t)vbr[0x27]<<24
                            );

                        
    vbr_info -> root_dir_cluster = ((uint32_t)vbr[0x2C]
                            |(uint32_t)vbr[0x2D]<<8
                            |(uint32_t)vbr[0x2E]<<16
                            |(uint32_t)vbr[0x2F]<<24
                            );

    
    
    vbr_info->fat1_sector = vbr_lba + vbr_info->reserved_sectors;
    
    // FAT32 lists 2 FAT tables for redundency, exFAT will not.
    if (vbr_info -> num_fats > 1 )
    {
        vbr_info -> fat2_sector = vbr_info -> fat1_sector + vbr_info -> sectors_per_fat;
    } else {
        vbr_info -> fat2_sector = 0;
    }

    vbr_info -> data_sector = vbr_info -> fat1_sector + (vbr_info -> sectors_per_fat) * (vbr_info -> num_fats);

    return VBR_VALID_SIGNATURE;
}





/**
 * Helper function that extracts long filename (LFN) chars from a single directory entry
 * and adds them onto an existing filename
 * 
 * @param lfn_entry      pointer to the first byte of a 32 byte directory entry
 * 
 * @param pos_of_chars   pointer to the index of the new filename chars parsed
 *                       from the function
 * 
 * @param filename       pointer to the filename being written to, usually derived 
 *                       from fat32_dir_slot_t.long_filename
 */                       
void parse_lfn (uint8_t * lfn_entry, uint32_t * pos_of_chars, char * filename){

    // Chars 1-5 begin at offset 0x01 from the start of the lfn entry
    for (uint8_t i = 0; i < 5; i++)
    {
        // Unicode stored little endian in 2 byte segments
        uint32_t unicode_char =  (uint32_t)lfn_entry[0x01 + 2*i]
                                |(uint32_t)lfn_entry[(0x01 + 1) + 2*i]<<8;
        if (unicode_char == 0x0000 // Null character
            || unicode_char == 0xFFFF // Invalid character
        ){return;} // If Null: End of name
        
        filename[(*pos_of_chars)++] = (char)unicode_char;
                    
    }

    // Chars 6-11 begin at offset 0x0E from the start of the lfn entry
    for (uint8_t i = 0; i < 6; i++)
    {
        // Unicode stored little endian in 2 byte segments
        uint32_t unicode_char =  (uint32_t)lfn_entry[0x0E + 2*i]
                                |(uint32_t)lfn_entry[(0x0E + 1) + 2*i]<<8;
        if (unicode_char == 0x0000 // Null character
            || unicode_char == 0xFFFF // Invalid character
        ){return;} // If Null: End of name
        
        filename[(*pos_of_chars)++] = (char)unicode_char;
                    
    }

    // Chars 12-13 begin at offset 0x1C from the start of the lfn entry
    for (uint8_t i = 0; i < 2; i++)
    {
        // Unicode stored little endian in 2 byte segments
        uint32_t unicode_char =  (uint32_t)lfn_entry[0x1C + 2*i]
                                |(uint32_t)lfn_entry[(0x1C + 1) + 2*i]<<8;
        if (unicode_char == 0x0000 // Null character
            || unicode_char == 0xFFFF // Invalid character
        ){return;} // If Null: End of name
        
        filename[(*pos_of_chars)++] = (char)unicode_char;
                    
    }
    
    return;
}




/**
 * In the FAT reads the value of the passed cluster
 * returns the value which corresponds to the next cluster
 * 
 * @param vbr             pointer to Volume Boot Record information
 * 
 * @param cluster         Index of the cluster to read in the FAT
 * 
 * @param next_cluster    Value at cluster index, represents next cluster link
 * 
 */
uint8_t fat32_read_entry (info_vbr_t * vbr, uint32_t cluster, uint32_t * next_cluster){// Only return error codes, so next_cluster must be updated using pointer access.

    uint32_t cluster_offset = cluster * 4; // Clusters are stored in the FAT as 4 byte values. offset of cluster from start of FAT in bytes
    uint32_t cluster_sector = vbr -> fat1_sector + cluster_offset / (vbr->bytes_per_sector); // sector in card that stores the cluster address
    uint32_t byte_offset = cluster_offset % vbr->bytes_per_sector; // returns offset of cluster within its sector


    // update fat1 cache if in a new cluster sector
    uint8_t result = fat32_fat1_cache_ensure(vbr, cluster_sector);
    if (result != FAT32_SUCCESS) {
        return result;
    }

    // Value of cluster is stored little endian at the byte offset within the buffer

    uint32_t cluster_value = ((uint32_t)g_fat1_cache_buf[byte_offset]
                            |(uint32_t)g_fat1_cache_buf[byte_offset + 1]<<8
                            |(uint32_t)g_fat1_cache_buf[byte_offset + 2]<<16
                            |(uint32_t)g_fat1_cache_buf[byte_offset + 3]<<24
                            );

    // The lower 28 bits of the cluster value contain the number for the next cluster in the chain. The upper 4 are reserved
    *next_cluster = cluster_value & 0x0FFFFFFF;

    return FAT32_READ_SUCCESS;
}



uint8_t fat32_follow_cluster_chain (uint32_t cluster_head, info_vbr_t * vbr,
                                    uint32_t * chain, // Stores record of visited clusters
                                    uint32_t * chain_length){
    
    uint32_t current_cluster = cluster_head;
    uint32_t count = 0;
    do{
        chain[count] = current_cluster;

        uint32_t next_cluster;
        if (fat32_read_entry(vbr, current_cluster, &next_cluster) != FAT32_READ_SUCCESS)
        {
            return FAT32_READ_ENTRY_ERR;
        }

        if (next_cluster == FAT_BAD_CLUSTER)
        {
            return FAT32_CORRUPTED_CLUSTER_ERR;
        }

        current_cluster = next_cluster;
        count++;
        
        
    }while(!check_eof(current_cluster));

    *chain_length = count;

    return FAT32_CLUSTER_MAP_SUCCESS;

}




/**
 * Helper function that returns the starting sector in the data region of the
 * passed cluster. Returns 0 if a cluster outside the data region is passed.
 * 
 * @param cluster   The cluster whose starting sector is being found
 * 
 * @param vbr       pointer to the struct containing VBR information
 * 
 */
uint32_t fat32_find_sector_from_cluster(uint32_t cluster, info_vbr_t * vbr){
    if(cluster < 2) return 0; // Return 0 if converting reserved clusters (0,1) -> not in data region
            // Cluster offset from data region (cluster 2)
    return vbr->data_sector + (cluster - 2)*vbr->sectors_per_cluster;

}




/**
 * Takes in raw sector bytes, extracts information at known memory addresses and propagates
 * a fat32_dir_entry struct with the information
 * 
 * @param raw_sector_entry    pointer to the start of a 32 byte directory entry
 * 
 * @param parsed_entry        pointer to a directory entry struct which contains file information
 *                            parsed from the function
 * 
 */
uint8_t fat32_parse_dir_entry (uint8_t * raw_sector_entry, fat32_dir_entry_t * parsed_entry){

    // Check for dir end flag
    if(raw_sector_entry[0] == 0x00){
        return FAT32_DIR_END;
    }

    // Check for deleted file flag
    if(raw_sector_entry[0] == 0xE5){
        parsed_entry->is_valid = false; // Disable entry if deleted
        return FAT32_DEL_ENTRY;
    }

    parsed_entry -> attributes = raw_sector_entry[0x0B];

    // Skip the system volume information --> hidden system folder
    if(parsed_entry->attributes == ATTR_VOLUME_ID){
        parsed_entry->is_valid = false;
        return FAT32_SUCCESS;
    }

    parsed_entry->is_valid = true;
    parsed_entry->is_directory = (parsed_entry->attributes & ATTR_DIRECTORY)!=0; // Retruns bool value based on attribute &
    parsed_entry-> has_long_name = false; // Assume 8.3 format

    // Collect high and low word in dir entry and convert from little endian
    parsed_entry->first_cluster = ((uint32_t)raw_sector_entry[0x15]<<24
                                |(uint32_t)raw_sector_entry[0x14]<<16
                                |(uint32_t)raw_sector_entry[0x1B]<<8
                                |(uint32_t)raw_sector_entry[0x1A]
                                );

    
    // Convert from little endian
    parsed_entry->file_size = ((uint32_t)raw_sector_entry[0x1C]
                            |(uint32_t)raw_sector_entry[0x1D]<<8
                            |(uint32_t)raw_sector_entry[0x1E]<<16
                            |(uint32_t)raw_sector_entry[0x1F]<<24
                            );


    if(parsed_entry->attributes == ATTR_LONG_NAME){
        parsed_entry->has_long_name = true;
        return FAT32_SUCCESS;
    }

    // First 11 bytes (0--10) contain filename(8) and extension(3)
    // Max file name will be 12 characters: name(8) + '.'(1) + extension(3)
    uint8_t pos = 0; // pos is used to handle names shorter than 8 chars
    for (uint8_t i = 0; i < 8;i++)
    {
        if (raw_sector_entry[i] != ' '){
            parsed_entry->filename[pos++] = raw_sector_entry[i];
        }
         
    }
    // Check if there is a file extension
    if (raw_sector_entry[8] != ' ')
    {
        parsed_entry->filename[pos++] = '.';
        for (uint8_t i = 8; i < 11; i++)
        {
            if(raw_sector_entry[i] != ' '){
                parsed_entry->filename[pos++] = raw_sector_entry[i];
            }
            
        }
        
    }
    parsed_entry->filename[pos] = '\0'; // Properly terminate filename

    return FAT32_SUCCESS;
}


uint8_t fat32_read_root_dir (info_vbr_t * vbr, fat32_dir_entry_t * entries, // Pointer to start of entry array
                    uint32_t max_entries, uint32_t * num_entries)
{   
    uint8_t buffer[512];
    uint8_t result;
    uint32_t entries_count = 0; 
    uint32_t current_cluster = vbr->root_dir_cluster;
    uint32_t clusters_visited = 0;

    
    char lfn_buffer[256] = {}; // 255 chars for name + 1 char for '\0' 
    bool has_lfn = false;

    if (!vbr || !entries || !num_entries || max_entries == 0
        || vbr->bytes_per_sector < 32 || vbr->sectors_per_cluster == 0) {
        return FAT32_INVALID_PARAM;
    }

    // FAT32 garuntees 32 bytes per directory entry, while bytes per sector is disk dependant 
    uint16_t entries_per_sector = vbr->bytes_per_sector / 32;

    // Iterate through each cluster in the root directory cluster chain.
    while (!check_eof(current_cluster))
    {
        if (current_cluster < FIRST_VALID_FAT_ENTRY) {
            *num_entries = entries_count;
            return FAT32_CORRUPTED_CLUSTER_ERR;
        }
        if (++clusters_visited > 256U) {
            *num_entries = entries_count;
            return FAT32_CORRUPTED_CLUSTER_ERR;
        }

        for (uint32_t i = 0; i < vbr->sectors_per_cluster; i++) // Loops through every sector in a cluster
        {
            uint32_t sector_addr = fat32_find_sector_from_cluster(current_cluster, vbr) + i;
            result = sd_read_sector(sector_addr, buffer); 
            if (result != SD_OK){
                *num_entries = entries_count;
                return SD_ERR_READ_CMD;
            }
            
            // Parse every entry in the sector
            for (uint16_t j = 0; j < entries_per_sector; j++) // Loops through every entry in a sector
            {
                uint8_t * raw_entry = &buffer[j*32]; // Entries are 32 bytes in root dir


                // Use established first byte identifiers
                // Exit loop when the end of the directory is reached
                if (raw_entry[0] == END_OF_DIR){ 
                    *num_entries = entries_count;
                    return FAT32_SUCCESS;
                } 
                // Skip deleted entries
                if (raw_entry[0] == DEL_ENTRY)
                {
                    has_lfn = false;
                    continue;
                }

                uint8_t attribute = raw_entry[0x0B]; 

                if (attribute == ATTR_LONG_NAME)
                {
                    uint8_t sequence = raw_entry[0]; // Sequence indicator of lfn format is stored at byte 0 of the raw entry
                    // The first lfn entry (final filename characters) is indicated by a mask w/ 0x40
                    if (sequence & 0x40)
                    {
                        has_lfn = true;
                        lfn_buffer[0] = '\0';

                    }

                    if (has_lfn)
                    {
                        char temp[14] = {0};  // Max 13 chars + null
                        uint32_t pos = 0;
                        parse_lfn(raw_entry, &pos, temp);
                        
                        // Prepend to existing LFN
                        char copy_buffer[256];
                        strcpy(copy_buffer, lfn_buffer);
                        strcpy(lfn_buffer, temp);
                        strcat(lfn_buffer, copy_buffer);
                    }
                    continue;

                }
                // Skip volume labels
                if (attribute == ATTR_VOLUME_ID)
                {
                    has_lfn = false;
                    continue;
                }
                

                fat32_dir_entry_t entry = {0};
                result = fat32_parse_dir_entry(raw_entry, &entry);

                if(result != FAT32_SUCCESS || !entry.is_valid){
                    has_lfn = false;
                    continue;
                }

                
                if (has_lfn && lfn_buffer[0] != '\0')
                {
                    strcpy(entry.long_filename, lfn_buffer);
                }
                else{
                    // Ensure long_filename always contains name even if in 8.3 format
                    strcpy(entry.long_filename, entry.filename);
                }
                if (entries_count >= max_entries) {
                    *num_entries = entries_count;
                    return FAT32_DIR_FULL;
                }
                entries[entries_count++] = entry;
                has_lfn = false;

            }

        }

        // Proceed to next cluster in chain
        uint32_t prev_cluster = current_cluster;
        result = fat32_read_entry(vbr, current_cluster, &current_cluster);
        if (result != FAT32_READ_SUCCESS) {
            *num_entries = entries_count;
            return FAT32_READ_ENTRY_ERR;
        }
        if (current_cluster == prev_cluster && !check_eof(current_cluster)) {
            *num_entries = entries_count;
            return FAT32_CORRUPTED_CLUSTER_ERR;
        }

    }
    *num_entries = entries_count;
    return FAT32_SUCCESS;

}




/**
 * Finds the starting sector of either the first or second FAT, depending on passed index
 * and the number of FAT copies the SD card has.
 * 
 * @param vbr         pointer to the VBR information struct
 * 
 * @param fat_idx     value of the requested FAT index either 0 or 1
 * 
 * @param base_out    pointer to the starting LBA of the requested fat sector
 * 
 */
static uint8_t fat32_fat_base_sector(info_vbr_t *vbr, uint8_t fat_idx, uint32_t *base_out) {
    if (vbr->num_fats == 2) {
        *base_out = (fat_idx == 0) ? vbr->fat1_sector : vbr->fat2_sector;
        return FAT32_SUCCESS;
    }
    if (vbr->num_fats == 1) {
        if (fat_idx == 0) {
            *base_out = vbr->fat1_sector;
            return FAT32_SUCCESS;
        }
        return FAT32_NO_FAT_COPY_ERR;
    }
    return FAT32_UNEXPECTED_AMOUNT_OF_FATS_ERR;
}



/**
 * Modifies the FAT by writting fat_value at cluster_index. This could either link two cluster
 * Mark the EOF, or mark the cluster as free
 * 
 * @param vbr    pointer to the VBR information struct
 * 
 * @param cluster_index   index in the FAT where the fat_value is to be written to.
 *                        represents what comes after the cluster. the FAT index has
 *                        the same value as the cluster number
 * 
 * @param fat_value   value written to the FAT. Could be next_cluster, FAT_BAD_CLUSTER, FAT_EOF
 *                    FAT_UNALLOCATED_CLUSTER
 * 
 */ 
uint8_t fat32_write_fat_entry(info_vbr_t * vbr, uint32_t cluster_index, uint32_t fat_value){
    uint32_t cluster_offset = cluster_index * 4U;
    uint32_t sector_in_fat = cluster_offset / (uint32_t)vbr->bytes_per_sector;
    uint32_t byte_offset = cluster_offset % (uint32_t)vbr->bytes_per_sector;


    for (uint8_t fat_idx = 0; fat_idx < vbr->num_fats; fat_idx++)
    {
        uint32_t base;
        uint8_t result = fat32_fat_base_sector(vbr, fat_idx, &base);
        if (result != FAT32_SUCCESS) {
            return result;
        }
        uint32_t sector = base + sector_in_fat;

        if (fat_idx == 0U) {
            result = fat32_fat1_cache_ensure(vbr, sector);
            if (result != FAT32_SUCCESS) {
                return result;
            }

            uint32_t existing = (uint32_t)g_fat1_cache_buf[byte_offset];
            existing |= (uint32_t)g_fat1_cache_buf[byte_offset + 1] << 8;
            existing |= (uint32_t)g_fat1_cache_buf[byte_offset + 2] << 16;
            existing |= (uint32_t)g_fat1_cache_buf[byte_offset + 3] << 24;

            // Upper 4 bits are reserved, so they are preserved in the modify
            uint32_t patch = (existing & 0xF0000000U) | (fat_value & 0x0FFFFFFFU);

            g_fat1_cache_buf[byte_offset]     = (uint8_t)(patch & 0xFF);
            g_fat1_cache_buf[byte_offset + 1] = (uint8_t)((patch >> 8)  & 0xFF);
            g_fat1_cache_buf[byte_offset + 2] = (uint8_t)((patch >> 16) & 0xFF);
            g_fat1_cache_buf[byte_offset + 3] = (uint8_t)((patch >> 24) & 0xFF);

            if (sd_write_sector(sector, g_fat1_cache_buf) != SD_OK) {
                return FAT32_WRITE_ENTRY_ERR;
            }
        } else {

            // Since we are not modifying the 1st fat we cannot use the cached sector / LBA
            if (sd_read_sector(sector, g_fat32_sector_buf) != SD_OK) {
                return FAT32_READ_ENTRY_ERR;
            }

            uint32_t existing = (uint32_t)g_fat32_sector_buf[byte_offset];
            existing |= (uint32_t)g_fat32_sector_buf[byte_offset + 1] << 8;
            existing |= (uint32_t)g_fat32_sector_buf[byte_offset + 2] << 16;
            existing |= (uint32_t)g_fat32_sector_buf[byte_offset + 3] << 24;

            // Upper 4 bits are reserved, so they are preserved in the modify
            uint32_t patch = (existing & 0xF0000000U) | (fat_value & 0x0FFFFFFFU);

            g_fat32_sector_buf[byte_offset]     = (uint8_t)(patch & 0xFF);
            g_fat32_sector_buf[byte_offset + 1] = (uint8_t)((patch >> 8)  & 0xFF);
            g_fat32_sector_buf[byte_offset + 2] = (uint8_t)((patch >> 16) & 0xFF);
            g_fat32_sector_buf[byte_offset + 3] = (uint8_t)((patch >> 24) & 0xFF);

            if (sd_write_sector(sector, g_fat32_sector_buf) != SD_OK) {
                return FAT32_WRITE_ENTRY_ERR;
            }
        }
    }

    return FAT32_SUCCESS;
}



/**
 * Iterates through the FAT, begining at some starting_cluster, until a cluster with the value 
 * FAT_UNALLOCATED_CLUSTER is found
 * 
 * @param vbr                 pointer to the VBR information struct
 * 
 * @param starting_cluster    Starting FAT index that the free cluster search is started from
 * 
 * @param free_cluster_out    pointer to the value that stores the found unallocated cluster
 * 
 */ 
uint8_t fat32_find_free_cluster_fast(info_vbr_t *vbr, uint32_t starting_cluster, uint32_t *free_cluster_out){

    if(!vbr) {return FAT32_INVALID_PARAM;}


    uint32_t total_fat_entries = (vbr->sectors_per_fat * (uint32_t)vbr->bytes_per_sector) / 4U; // 4 bytes per FAT entry

    for (uint32_t entry_idx = starting_cluster; entry_idx < total_fat_entries; entry_idx++)
    {
        uint32_t entry_val = 0;
        if(fat32_read_entry(vbr, entry_idx, &entry_val) != FAT32_READ_SUCCESS){
            return FAT32_READ_ENTRY_ERR;
        }

        if(entry_val == FAT_UNALLOCATED_CLUSTER){
            *free_cluster_out = entry_idx;
            return FAT32_SUCCESS;
        }
    }

    return FAT32_NO_FREE_CLUSTER;
}




/**
 * Wrapper for find_free_cluster_fast that scans the entire FAT table beggining from
 * the valid data region, rather than some starting cluster
 * 
 * @param vbr                 pointer to the VBR information struct
 * 
 * @param free_cluster_out    pointer to the value that stores the found unallocated cluster
 * 
 */ 
uint8_t fat32_find_free_cluster(info_vbr_t * vbr, uint32_t * free_cluster_out){

    uint8_t result = fat32_find_free_cluster_fast(vbr, FIRST_VALID_FAT_ENTRY, free_cluster_out);
    if(result != FAT32_SUCCESS) {return result;}

    return FAT32_SUCCESS;
}



/**
 * Repeatedly calls write_fat_entry() until a success is recorded, or a set number of tries is 
 * reached (NUM_FAT_WRITE_RETRY)
 * 
 * @param vbr        pointer to the VBR information struct
 * 
 * @param cluster    index in the FAT where the fat_value is to be written to.
 *                   represents what comes after the cluster. the FAT index has
 *                   the same value as cluster
 * 
 * @param value      value written to the FAT. Could be next_cluster, FAT_BAD_CLUSTER, FAT_EOF
 *                   FAT_UNALLOCATED_CLUSTER
 * 
 */ 
static uint8_t fat32_write_fat_entry_retry(info_vbr_t *vbr, uint32_t cluster, uint32_t value) {
    uint8_t result = FAT32_WRITE_ENTRY_ERR;
    for (uint32_t retry = 0; retry <= NUM_FAT_WRITE_RETRY; retry++) {
        result = fat32_write_fat_entry(vbr, cluster, value);
        if (result == FAT32_SUCCESS) {
            return FAT32_SUCCESS;
        }
    }
    return result;
}



/**
 * Frees a FAT cluster chain by repeatedly linking the head
 * two nodes forward and deleting the intermediary cluster node. This
 * ensures that even if there is a write error in the middle of freeing
 * the chain, the head will still point to the rest of the nodes, preventing
 * leaked space
 * 
 * @param vbr             pointer to the VBR information struct
 * 
 * @param cluster_head    FAT index for the first cluster in the chain
 * 
 */
uint8_t fat32_free_chain(info_vbr_t *vbr, uint32_t cluster_head) {
    if (cluster_head < FIRST_VALID_FAT_ENTRY) {
        return FAT32_EMPTY_CHAIN_ERR;
    }

    uint32_t head = cluster_head;

    while (true) {
        uint32_t second;
        uint8_t result = fat32_read_entry(vbr, head, &second);
        if (result != FAT32_READ_SUCCESS) {
            return result;
        }
        if (second == FAT_BAD_CLUSTER) {
            return FAT32_CORRUPTED_CLUSTER_ERR;
        }

        if (check_eof(second)) {
            return fat32_write_fat_entry_retry(vbr, head, FAT_UNALLOCATED_CLUSTER);
        }

        uint32_t after_second;
        result = fat32_read_entry(vbr, second, &after_second);
        if (result != FAT32_READ_SUCCESS) {
            return result;
        }
        if (after_second == FAT_BAD_CLUSTER) {
            return FAT32_CORRUPTED_CLUSTER_ERR;
        }

        result = fat32_write_fat_entry_retry(vbr, second, FAT_UNALLOCATED_CLUSTER);
        if (result != FAT32_SUCCESS) {
            return result;
        }

        result = fat32_write_fat_entry_retry(vbr, head, after_second);
        if (result != FAT32_SUCCESS) {
            (void)fat32_write_fat_entry_retry(vbr, second, after_second);
            return result;
        }
    }
}




/**
 * In the FAT a linked list is created by continously advancing an EOF marker to a new node, and writting
 * the new cluster value to the previous one
 * 
 * @param vbr                  pointer to the VBR information struct
 * 
 * @param num_cluster          The amount of clusters to allocated in the chain
 * 
 * @param first_cluster_out    Pointer to the head of the allocated chain   
 * 
 */ 
uint8_t fat32_allocate_chain (info_vbr_t * vbr, uint32_t num_clusters, uint32_t * first_cluster_out)
{
    uint32_t prev_cluster = 0;

    for (uint32_t i = 0; i < num_clusters; i++)
    {
        uint32_t current_cluster = 0;

        uint8_t result = FAT32_SUCCESS;
        
        result = fat32_find_free_cluster_fast(vbr, g_cluster_hint, &current_cluster);
            
        if (result != FAT32_SUCCESS) return result;

        result = fat32_write_fat_entry(vbr, current_cluster, FAT_EOF_MAX);
        if(result != FAT32_SUCCESS){
            g_cluster_hint = FIRST_VALID_FAT_ENTRY;

            // When the chain has grown beyond a single node we free it to prevent a leak
            if(i != 0){
                (void)fat32_free_chain(vbr, *first_cluster_out);
            }
            return result;
        }

        if (i == 0){
            *first_cluster_out = current_cluster;
        } else {
            result = fat32_write_fat_entry(vbr, prev_cluster, current_cluster);
            if(result != FAT32_SUCCESS){
                g_cluster_hint = FIRST_VALID_FAT_ENTRY;
                (void)fat32_free_chain(vbr, *first_cluster_out);
                (void)fat32_write_fat_entry(vbr, current_cluster, FAT_UNALLOCATED_CLUSTER);
                return result;
            }
        }

        prev_cluster = current_cluster;
        g_cluster_hint = prev_cluster;
    }

    return FAT32_SUCCESS;
}




/**
 * Reads the SD card and extracts metadata to populate the Volume
 * Boot Record, and Master Boot Record structs. Invalidates the current
 * fat1 cache
 * 
 * @param vbr          pointer to the VBR information struct
 * 
 * @param partition    pointer to the MBR information struct
 * 
 */ 
uint8_t fat32_mount(info_vbr_t *vbr, partition_entry_t *partition) {
    
    fat32_fat1_cache_invalidate();

    if (init_SD() != SD_OK) {
        return FAT32_MOUNT_SD_ERR;
    }

    if (sd_read_sector(0, g_fat32_sector_buf) != SD_OK) {
        return FAT32_MOUNT_SD_ERR;
    }
    if (parse_mbr(g_fat32_sector_buf, partition) != MBR_VALID_SIGNATURE) {
        return FAT32_MOUNT_MBR_ERR;
    }

    if (sd_read_sector(partition->vbr_start, g_fat32_sector_buf) != SD_OK) {
        return FAT32_MOUNT_SD_ERR;
    }
    if (parse_vbr(g_fat32_sector_buf, vbr, partition->vbr_start) != VBR_VALID_SIGNATURE) {
        return FAT32_MOUNT_VBR_ERR;
    }

    return FAT32_SUCCESS;
}

uint32_t fat32_bytes_per_cluster(const info_vbr_t *vbr) {
    return (uint32_t)vbr->sectors_per_cluster * (uint32_t)vbr->bytes_per_sector;
}

uint32_t fat32_clusters_for_size(const info_vbr_t *vbr, uint32_t size) {
    uint32_t bpc = fat32_bytes_per_cluster(vbr);
    if (size == 0) {
        return 0;
    }

    // Ceiling integer math for proper cluster allocation
    return (size + bpc - 1U) / bpc;
}

// replace with standard toupper...
static char fat32_toupper_char(char c) {
    if (c >= 'a' && c <= 'z') {
        // down shift c by 32 (a - A) to convert ASCII to uppercase
        return (char)(c - ('a' - 'A'));
    }
    return c;
}



/**
 * Helper function that compares a passed character to an 
 * array of forbidden in a FAT32 file system
 * 
 * @param c    character to be checked
 * 
 */ 
static bool fat32_is_valid_83_char(char c){

    // Chars forbidden by fat32
    const char * forbidden = "\"*+,/:;<=>?[\\]|\0";

    // return false on any empty ascii characters
    if(c < 0x20) return false;
    // Compare forbidden with c, returns null if there is no match 
    return strchr(forbidden, c) == NULL;
}



/**
 * Formats a passed file name into an 8.3 format. removes
 * '.', truncates LFN to 8 chars, and extensions to 3 chars
 * 
 * @param name    pointer to the name to converted
 * 
 * @param out83    array containing converted name
 * 
 */ 
void fat32_name_to_83(const char *name, char out83[11]) {

    // in 83 fat32 requires space padding
   memset(out83, ' ', 11);
   uint8_t base_idx = 0;
   uint8_t ext_idx = 0;
   bool in_ext = false;

   for(const char *pntr = name; *pntr != '\0'; pntr++){

        unsigned char c = (unsigned char)fat32_toupper_char(*pntr);

        if(c == '.'){
            in_ext= true; 
            ext_idx = 0; 
            continue;
        }
        if(!fat32_is_valid_83_char(c)) {continue;}


        if(!in_ext){
            // Truncate base chars past 8
            if(base_idx < 8) {out83[base_idx++] = c;}
        } else {
            // Truncate ext chars past 3
            if(ext_idx < 3) {out83[8 + ext_idx++] = c;}
        }
   }
}

/** 
 * Compares a passed 8.3 name with an 8.3 name grepped from a dir entry
 * 
 * @param name    name that is desired
 * 
 * @param entry    pointer to dir entry struct (contains name we are checking)
 * 
 */ 
bool fat32_name_matches(const char *name, const fat32_dir_entry_t *entry) {
    char want83[11];
    char have83[11];

    fat32_name_to_83(name, want83);

    fat32_name_to_83(entry->filename, have83);
    for (uint8_t i = 0; i < 11; i++) {
        if (want83[i] != have83[i]) {
            break;
        }
        if (i == 10) {
            return true;
        }
    }

    fat32_name_to_83(entry->long_filename, have83);
    for (uint8_t i = 0; i < 11; i++) {
        if (want83[i] != have83[i]) {
            return false;
        }
    }
    return true;
}


/**
 * Wrapper for fat32_find_file_slot. discards the gathered information about the entry location in
 * the directory
 * 
 * @param vbr            pointer to the VBR information struct
 * 
 * @param name           filename to search
 * 
 * @param entry_out      pointer to found dir entry struct
 * 
 */ 
uint8_t fat32_find_file(const info_vbr_t *vbr, const char *name, fat32_dir_entry_t *entry_out) {
    fat32_dir_slot_t unused_slot = {0};
    uint8_t result = fat32_find_file_slot((info_vbr_t *)vbr, name, entry_out, &unused_slot);
    if (result == FAT32_SUCCESS && entry_out->is_directory) {
        return FAT32_FILE_NOT_FOUND;
    }
    return result;
}


/**
 * For any directory (root or sub) searches for the caller passed file. LFN files have their
 * names built, then compared, while 8.3 names are compared directly
 * 
 * @param vbr            pointer to the VBR information struct
 * 
 * @param name           filename to search
 * 
 * @param entry_out      pointer to found dir entry struct 
 * 
 * @param slot_out       pointer to found dir slot struct
 * 
 * @param dir_cluster    first cluster of the directory being searched
 * 
 */ 
uint8_t fat32_find_in_dir(info_vbr_t *vbr, const char *name, fat32_dir_entry_t *entry_out,
                        fat32_dir_slot_t *slot_out, uint32_t dir_cluster){

    if(dir_cluster < FIRST_VALID_FAT_ENTRY) {return FAT32_FILE_OUTSIDE_DATA_RGN_ERR;}

    if (vbr == 0 || entry_out == 0 || slot_out == 0 || name == 0) {

        return FAT32_INVALID_PARAM;
    }

    uint32_t current_cluster = dir_cluster;
    uint16_t entries_per_sector = vbr->bytes_per_sector / 32U;
    bool has_lfn = false;

    while (!check_eof(current_cluster)) {
        for (uint32_t s = 0; s < vbr->sectors_per_cluster; s++) {
            
            uint32_t sector_lba = fat32_find_sector_from_cluster(current_cluster, vbr) + s;
            if (sd_read_sector(sector_lba, g_fat32_sector_buf) != SD_OK) {
                return FAT32_READ_FILE_ERR;
            }

            for (uint16_t j = 0; j < entries_per_sector; j++) {
                uint8_t *raw = &g_fat32_sector_buf[j * 32];

                if (raw[0] == END_OF_DIR) {
                    return FAT32_FILE_NOT_FOUND;
                }
                if (raw[0] == DEL_ENTRY) {
                    has_lfn = false;
                    continue;
                }
                uint8_t attribute = raw[0x0B];
                if (attribute == ATTR_LONG_NAME) {
                    uint8_t sequence = raw[0];
                    if (sequence & 0x40U) {
                        has_lfn = true;
                        g_lfn_buf[0] = '\0';
                    }

                    if (has_lfn) {
                        char temp[14] = {0};
                        uint32_t pos = 0;
                        parse_lfn(raw, &pos, temp);

                        size_t len = strlen(g_lfn_buf);
                        if (len + strlen(temp) < sizeof(g_lfn_buf) - 1) {
                            memmove(g_lfn_buf + strlen(temp), g_lfn_buf, len + 1);  // make room at front
                            memcpy(g_lfn_buf, temp, strlen(temp));
                        }
                    }
                    continue;
                }
                if (attribute == ATTR_VOLUME_ID) {
                    has_lfn = false;
                    continue;
                }

                if (fat32_parse_dir_entry(raw, &g_dir_scratch) != FAT32_SUCCESS || !g_dir_scratch.is_valid) {
                    has_lfn = false;
                    continue;
                }
                if (has_lfn && g_lfn_buf[0] != '\0') {
                    strcpy(g_dir_scratch.long_filename, g_lfn_buf);
                } else {
                    strcpy(g_dir_scratch.long_filename, g_dir_scratch.filename);
                }
                has_lfn = false;

                if (fat32_name_matches(name, &g_dir_scratch)) {
                    *entry_out = g_dir_scratch;
                    slot_out->sector_lba = sector_lba;
                    slot_out->entry_index = j;
                    return FAT32_SUCCESS;
                }
            }
        }

        uint32_t next_cluster;
        if (fat32_read_entry(vbr, current_cluster, &next_cluster) != FAT32_READ_SUCCESS) {
            return FAT32_READ_ENTRY_ERR;
        }
        current_cluster = next_cluster;
    }

    return FAT32_FILE_NOT_FOUND;

}



/**
 * Wrapper for fat32_find_in_dir that searhces only the root directory for the desired file
 * 
 * @param vbr            pointer to the VBR information struct
 * 
 * @param name           filename to search
 * 
 * @param entry_out      pointer to found dir entry struct 
 * 
 * @param slot_out       pointer to found dir slot struct
 * 
 */ 
uint8_t fat32_find_file_slot(info_vbr_t *vbr, const char *name, fat32_dir_entry_t *entry_out,
                             fat32_dir_slot_t *slot_out) {

    uint8_t result = fat32_find_in_dir(vbr, name, entry_out, slot_out, vbr->root_dir_cluster);
    if(result != FAT32_SUCCESS){

        return result;
    }
    
    return FAT32_SUCCESS;
}


/**
 * For all sectors in a selected cluster a zero filled buffer is written
 * to them
 * 
 * @param vbr        pointer to the VBR information struct
 * 
 * @param cluster    cluster to be zeroed
 * 
 */ 
uint8_t fat32_zero_cluster(info_vbr_t *vbr, uint32_t cluster) {

    memset(g_fat32_sector_buf, 0, sizeof(g_fat32_sector_buf));
    uint32_t base = fat32_find_sector_from_cluster(cluster, vbr);

    if(sd_write_sectors(base, g_fat32_sector_buf, vbr->sectors_per_cluster) != SD_OK){
        return FAT32_WRITE_FILE_ERR;
    }
    
    return FAT32_SUCCESS;
}


/**
 * Writes len bytes from buf into an existing file cluster chain starting at offset.
 * Follows the FAT cluster chain sector by sector, reading and modifying partial
 * sectors before writing them back to the SD card. An optional cursor can resume
 * a previous write without re-walking the chain from the first cluster.
 *
 * @param vbr                 pointer to the VBR information struct
 *
 * @param first_cluster       FAT index of the first cluster in the file chain
 *
 * @param file_size           total size of the file in bytes
 *
 * @param offset              byte offset into the file where writing begins
 *
 * @param buf                 pointer to the data to write
 *
 * @param len                 number of bytes to write
 *
 * @param bytes_written_out   pointer to the value that stores the amount written
 *
 * @param cursor              optional pointer to resume position in the cluster chain;
 *                            updated on success if not NULL
 *
 */
uint8_t fat32_write_file_data(info_vbr_t *vbr, uint32_t first_cluster, uint32_t file_size,
                              uint32_t offset, const uint8_t *buf, uint32_t len,
                              uint32_t *bytes_written_out,
                              fat32_write_cursor_t *cursor) {
    if (!vbr || !buf || !bytes_written_out) {
        return FAT32_INVALID_PARAM;
    }

    *bytes_written_out = 0U;

    if (len == 0) {
        return FAT32_SUCCESS;
    }

    if (offset >= file_size) {
        return FAT32_SUCCESS;
    }

    if (file_size > 0 && first_cluster < FIRST_VALID_FAT_ENTRY) {
        return FAT32_FILE_OUTSIDE_DATA_RGN_ERR;
    }

    const uint32_t sector_bytes = vbr->bytes_per_sector;
    const uint32_t sectors_per_cluster = vbr->sectors_per_cluster;
    const uint32_t cluster_bytes = sectors_per_cluster * sector_bytes;

    const uint32_t writable = file_size - offset;
    if (len > writable) {
        len = writable;
    }


    uint32_t current_cluster;
    uint32_t file_pos;
    if (cursor != NULL && cursor->file_pos <= offset) {
        current_cluster = cursor->current_cluster;
        file_pos = cursor->file_pos;
    } else {
        current_cluster = first_cluster;
        file_pos = 0U;
    }


    while (file_pos + cluster_bytes <= offset) {
        if (check_eof(current_cluster)) {
            return FAT32_CORRUPT_LEN_ERR;
        }

        uint32_t next_cluster;
        if (fat32_read_entry(vbr, current_cluster, &next_cluster) != FAT32_READ_SUCCESS) {
            return FAT32_READ_ENTRY_ERR;
        }
        if (next_cluster == FAT_BAD_CLUSTER) {
            return FAT32_CORRUPTED_CLUSTER_ERR;
        }

        current_cluster = next_cluster;
        file_pos += cluster_bytes;
    }



    uint32_t bytes_written = 0;

    while (bytes_written < len) {

        // If we are at the EOF we should have exited the loop
        if (check_eof(current_cluster)) {
            *bytes_written_out = bytes_written;
            return FAT32_CORRUPT_LEN_ERR;
        }


        const uint32_t base_sector = fat32_find_sector_from_cluster(current_cluster, vbr);

        uint32_t start_sector = 0U; // first sector in cluster
        uint32_t in_sector_offset = 0U; // byte offset in start_sector

        // If we are mid-way through a cluster, we calculate the offset
        if (file_pos <= offset && offset < file_pos + cluster_bytes) {
            uint32_t cluster_byte_offset = offset - file_pos;
            start_sector = cluster_byte_offset / sector_bytes;
            in_sector_offset = cluster_byte_offset % sector_bytes;
        }


        for (uint32_t sec = start_sector;
             sec < vbr->sectors_per_cluster && bytes_written < len;
             sec++) {



            const uint32_t dst_start = (sec == start_sector) ? in_sector_offset : 0U;
            const uint32_t available = sector_bytes - dst_start;
            const uint32_t bytes_remaining = len - bytes_written;
            const uint32_t to_copy = (available < (len - bytes_written)) ? available : (len - bytes_written);


            if (to_copy == 0) {
                break;
            }

            // No in sector offset, with more than a sector of bytes to write
            if (dst_start == 0 && bytes_remaining > sector_bytes){

                uint32_t sectors_avail_in_cluster = sectors_per_cluster - sec;
                uint32_t full_sectors_needed = bytes_remaining / sector_bytes;

                if(full_sectors_needed > sectors_avail_in_cluster){
                    full_sectors_needed = sectors_avail_in_cluster;
                }


                if(full_sectors_needed >= 2U){

                    const uint32_t multi_bytes = full_sectors_needed * sector_bytes;


                    uint8_t result = sd_write_sectors(base_sector + sec, buf + bytes_written, full_sectors_needed);

                    if (result != SD_OK)
                    {
                        *bytes_written_out = bytes_written;
                        return result; //FAT32_MULTI_WRTIE_ERR;
                    }

                    bytes_written += multi_bytes;
                    sec += full_sectors_needed - 1U; // -1U as sec is incremented at the loop start

                    continue;
                }
            }

            // No in sector offset, with one sector to write
            if (dst_start == 0 && bytes_remaining == sector_bytes)
            {
                memcpy(g_fat32_sector_buf, buf + bytes_written, sector_bytes);

            } 
            else // A partial sector exsits
            {
                if (sd_read_sector(base_sector + sec, g_fat32_sector_buf) != SD_OK)
                {
                    *bytes_written_out = bytes_written;
                    return FAT32_READ_SECTOR_ERR;
                }

                // Modify sector buffer with partial sector data
                memcpy(g_fat32_sector_buf + dst_start, buf + bytes_written, to_copy);

            }

            if(sd_write_sector(base_sector + sec, g_fat32_sector_buf) != SD_OK)
            {
                *bytes_written_out = bytes_written;
                return FAT32_WRITE_FILE_ERR;
            }

            bytes_written += to_copy;
        }

        if (bytes_written < len) {
            file_pos += cluster_bytes;

            uint32_t next_cluster;
            if (fat32_read_entry(vbr, current_cluster, &next_cluster) != FAT32_READ_SUCCESS) {
                *bytes_written_out = bytes_written;
                return FAT32_READ_ENTRY_ERR;
            }

            if (next_cluster == FAT_BAD_CLUSTER) {
                *bytes_written_out = bytes_written;
                return FAT32_CORRUPTED_CLUSTER_ERR;
            }

            current_cluster = next_cluster;
        }
    }

    *bytes_written_out = bytes_written;

    if (cursor != NULL) {
        cursor->current_cluster = current_cluster;
        cursor->file_pos = file_pos;
    }

    return FAT32_SUCCESS;
}


/**
 * reads len bytes from an existing file cluster chain starting at offset.
 * Follows the FAT cluster chain sector by sector, reading partial
 * sectors from the SD card. An optional cursor can resume
 * a previous write without re-walking the chain from the first cluster.
 *
 * @param vbr                 pointer to the VBR information struct
 *
 * @param first_cluster       FAT index of the first cluster in the file chain
 *
 * @param file_size           total size of the file in bytes
 *
 * @param offset              byte offset into the file where writing begins
 *
 * @param buf                 pointer to the data to write
 *
 * @param len                 number of bytes to write
 *
 * @param bytes_read_out      pointer to the value that stores the amount read
 *
 * @param cursor              optional pointer to resume position in the cluster chain;
 *                            updated on success if not NULL
 *
 */

uint8_t fat32_read_file_data(info_vbr_t *vbr, uint32_t first_cluster, uint32_t file_size,
                              uint32_t offset, uint8_t *buf, uint32_t len,
                              uint32_t *bytes_read_out,
                              fat32_write_cursor_t *cursor){


    if (!vbr || !buf || !bytes_read_out) {
        return FAT32_INVALID_PARAM;
    }

    *bytes_read_out = 0U;

    if (len == 0) {
        return FAT32_SUCCESS;
    }

    if (offset >= file_size) {
        return FAT32_SUCCESS;
    }

    if (file_size > 0 && first_cluster < FIRST_VALID_FAT_ENTRY) {
        return FAT32_FILE_OUTSIDE_DATA_RGN_ERR;
    }

    const uint32_t sector_bytes = vbr->bytes_per_sector;
    const uint32_t sectors_per_cluster = vbr->sectors_per_cluster;
    const uint32_t cluster_bytes = sectors_per_cluster * sector_bytes;

    const uint32_t readable = file_size - offset;
    if (len > readable) {
        len = readable;
    }


    uint32_t current_cluster;
    uint32_t file_pos;
    if (cursor != NULL && cursor->file_pos <= offset) {
        current_cluster = cursor->current_cluster;
        file_pos = cursor->file_pos;
    } else {
        current_cluster = first_cluster;
        file_pos = 0U;
    }


    while (file_pos + cluster_bytes <= offset) {
        if (check_eof(current_cluster)) {
            return FAT32_CORRUPT_LEN_ERR;
        }

        uint32_t next_cluster;
        if (fat32_read_entry(vbr, current_cluster, &next_cluster) != FAT32_READ_SUCCESS) {
            return FAT32_READ_ENTRY_ERR;
        }
        if (next_cluster == FAT_BAD_CLUSTER) {
            return FAT32_CORRUPTED_CLUSTER_ERR;
        }

        current_cluster = next_cluster;
        file_pos += cluster_bytes;
    }


    uint32_t bytes_read = 0;

    while (bytes_read < len) {
        
        // If we are at the EOF we should have exited the loop
        if(check_eof(current_cluster))
        {
            *bytes_read_out = bytes_read;
            return FAT32_CORRUPT_LEN_ERR;
        }


        const uint32_t base_sector = fat32_find_sector_from_cluster(current_cluster, vbr);

        uint32_t start_sector = 0U; // first sector in cluster
        uint32_t in_sector_offset = 0U; // byte offset in start_sector

        // If we are mid-way through a cluster, we calculate the offset
        if (file_pos <= offset && offset < file_pos + cluster_bytes) {
            uint32_t cluster_byte_offset = offset - file_pos;
            start_sector = cluster_byte_offset / sector_bytes;
            in_sector_offset = cluster_byte_offset % sector_bytes;
        }

        for (uint32_t sec = start_sector;
             sec < vbr->sectors_per_cluster && bytes_read < len;
             sec++)
        {

            const uint32_t dst_start = (sec == start_sector) ? in_sector_offset : 0U;
            const uint32_t available = sector_bytes - dst_start;
            const uint32_t bytes_remaining = len - bytes_read;
            const uint32_t to_copy = (available < (len - bytes_read)) ? available : (len - bytes_read);


            if (to_copy == 0) {
                break;
            }


            if (dst_start == 0 && bytes_remaining > sector_bytes)
            {
                uint32_t sectors_avail_in_cluster = sectors_per_cluster - sec;
                uint32_t full_sectors_needed = bytes_remaining / sector_bytes;

                if(full_sectors_needed > sectors_avail_in_cluster){
                    full_sectors_needed = sectors_avail_in_cluster;
                }

                if(full_sectors_needed >= 2U){

                    const uint32_t multi_bytes = full_sectors_needed * sector_bytes;

                    uint8_t result = sd_read_sectors(base_sector + sec, buf + bytes_read, full_sectors_needed);

                    if (result != SD_OK)
                    {
                        *bytes_read_out = bytes_read;
                        return result;
                    }

                    bytes_read += multi_bytes;
                    sec += full_sectors_needed - 1U; // -1U as sec is incremented at the loop start

                    continue;
                }
            }
            // No in sector offset, with one sector to write
            if (dst_start == 0 && bytes_remaining == sector_bytes)
            {
                if(sd_read_sector(base_sector + sec, buf + bytes_read) != SD_OK)
                {
                    *bytes_read_out = bytes_read;
                    return FAT32_READ_SECTOR_ERR;
                }

            } 
            else
            {
                if (sd_read_sector(base_sector + sec, g_fat32_sector_buf) != SD_OK)
                {
                    *bytes_read_out = bytes_read;
                    return FAT32_READ_SECTOR_ERR;
                }

                memcpy(buf + bytes_read, g_fat32_sector_buf + dst_start, to_copy);
            }

            bytes_read += to_copy;
        }

        if (bytes_read < len)
        {
            file_pos += cluster_bytes;

            uint32_t next_cluster;
            if (fat32_read_entry(vbr, current_cluster, &next_cluster) != FAT32_READ_SUCCESS) {
                *bytes_read_out = bytes_read;
                return FAT32_READ_ENTRY_ERR;
            }

            if (next_cluster == FAT_BAD_CLUSTER) {
                *bytes_read_out = bytes_read;
                return FAT32_CORRUPTED_CLUSTER_ERR;
            }

            current_cluster = next_cluster;
        }
    }

    *bytes_read_out = bytes_read;

    if (cursor != NULL) {
        cursor->current_cluster = current_cluster;
        cursor->file_pos = file_pos;
    }

    return FAT32_SUCCESS;

}

/**
 * Allocates a cluster chain of length size, and writes the data from the pointer to that cluster chain.
 * This function is used only in the tests in file_operations.c, and has no data streaming features.
 * 
 * @param vbr                  pointer to the VBR information struct
 * 
 * @param data                 pointer to the start of the write data
 * 
 * @param size                 length of the file in bytes
 * 
 * @param first_cluster_out    pointer to the first cluster of the allocated chain - written by function
 * 
 */
uint8_t fat32_write_file(info_vbr_t *vbr, const uint8_t *data, uint32_t size, uint32_t *first_cluster_out) {

    // NULL param check
    if (!vbr || !first_cluster_out) {
        return FAT32_INVALID_PARAM;
    }

    // 0 byte file no-op
    if (size == 0) {
        *first_cluster_out = 0;
        return FAT32_SUCCESS;
    }

    // Empty file error
    if (!data) {
        return FAT32_INVALID_PARAM;
    }

    uint32_t num_clusters = fat32_clusters_for_size(vbr, size);
    uint32_t first_cluster = 0;
    uint8_t result = fat32_allocate_chain(vbr, num_clusters, &first_cluster);



    if (result != FAT32_SUCCESS) {
        fat32_free_chain(vbr, first_cluster);
        return result;
    }

    uint32_t current_cluster = first_cluster;
    for (uint32_t cluster_idx = 0; cluster_idx < num_clusters; cluster_idx++) {
        result = fat32_zero_cluster(vbr, current_cluster);
        if (result != FAT32_SUCCESS) {
            fat32_free_chain(vbr, first_cluster);
            return result;
        }

        if (cluster_idx + 1U < num_clusters) {
            uint32_t next_cluster;
            if (fat32_read_entry(vbr, current_cluster, &next_cluster) != FAT32_READ_SUCCESS) {
                fat32_free_chain(vbr, first_cluster);
                return FAT32_WRITE_FILE_ERR;
            }
            if (next_cluster == FAT_BAD_CLUSTER) {
            fat32_free_chain(vbr, first_cluster);
                return FAT32_CORRUPTED_CLUSTER_ERR;
            }
            current_cluster = next_cluster;
        }
    }

    fat32_write_cursor_t cursor;

    cursor.current_cluster = first_cluster;
    cursor.file_pos = 0U;

    uint32_t bytes_written = 0;
    result = fat32_write_file_data(vbr, first_cluster, size, 0, data, size, &bytes_written, &cursor);
    
    if (result != FAT32_SUCCESS || bytes_written != size) {
        fat32_free_chain(vbr, first_cluster);
        return FAT32_WRITE_FILE_ERR;
    }

    *first_cluster_out = first_cluster;
    return FAT32_SUCCESS;
}


/**
 * Iterates through all clusters and sectors in the root dir and searches for an
 * entry marked free. The first deleted entry is marked, and used only if no free
 * entry is found in the current cluster. If all entries in the dir entry are being
 * used, a new directory cluster is allocated.
 * 
 * @param vbr         pointer to the VBR information struct
 * 
 * @param slot_out    pointer to the dir information struct (holds slot LBA, and index in sector)
 * 
 */ 
uint8_t fat32_find_free_dir_slot(info_vbr_t *vbr, fat32_dir_slot_t *slot_out) {
    
    uint32_t current_cluster = vbr->root_dir_cluster;
    uint32_t prev_cluster = current_cluster;
    uint16_t entries_per_sector = vbr->bytes_per_sector / 32U;


    bool found_deleted = false;
    fat32_dir_slot_t deleted_slot = {0};

    while (!check_eof(current_cluster)) {
        for (uint32_t s = 0; s < vbr->sectors_per_cluster; s++) {
            uint32_t sector_lba = fat32_find_sector_from_cluster(current_cluster, vbr) + s;
            if (sd_read_sector(sector_lba, g_fat32_sector_buf) != SD_OK) {
                return FAT32_READ_FILE_ERR;
            }

            for (uint16_t j = 0; j < entries_per_sector; j++) {
                uint8_t entry = g_fat32_sector_buf[j * 32];
                if (entry == END_OF_DIR) {
                    slot_out->sector_lba = sector_lba;
                    slot_out->entry_index = j;
                    return FAT32_SUCCESS;
                }
                if (entry == DEL_ENTRY && !found_deleted) {
                    deleted_slot.sector_lba = sector_lba;
                    deleted_slot.entry_index = j;
                    found_deleted = true;
                }
            }
        }

        uint32_t next_cluster;
        if (fat32_read_entry(vbr, current_cluster, &next_cluster) != FAT32_READ_SUCCESS) {
            return FAT32_READ_ENTRY_ERR;
        }
        prev_cluster = current_cluster;
        current_cluster = next_cluster;

    }

    if (found_deleted) {
        *slot_out = deleted_slot;
        return FAT32_SUCCESS;
    }


    // Expand directory chain
    uint32_t new_dir_cluster;
    fat32_allocate_chain(vbr, 1U, &new_dir_cluster);

    if(fat32_zero_cluster(vbr, new_dir_cluster) != FAT32_SUCCESS){

        uint8_t result = fat32_free_chain(vbr, new_dir_cluster);
        if(result != FAT32_SUCCESS) {return result;}

        return FAT32_NEW_DIR_CLSTR_ERR;
    }

    
    if(fat32_write_fat_entry(vbr, prev_cluster, new_dir_cluster) != FAT32_SUCCESS){
        return FAT32_WRITE_ENTRY_ERR;
    }

    slot_out->sector_lba = fat32_find_sector_from_cluster(new_dir_cluster, vbr);
    slot_out->entry_index = 0;

    return FAT32_SUCCESS;
}



/**
 * Helper function that creates a dummy DOS formatted time for dir entries.
 * Does not return the actual creation / access time
 * 
 * @param dos_time    pointer to the time value HH:MM:SS
 * 
 * @param dos_date    pointer to the data value YYYY:MM:DD
 * 
 */ 
static void fat32_pack_dos_time_date(uint16_t *dos_time, uint16_t *dos_date) {
    *dos_time = (12U << 11) | (0U << 5);
    *dos_date = ((2026U - 1980U) << 9) | (5U << 5) | 18U;
}




/**
 * At an LBA and index provided by the caller modifies the sector by overwritting data with what is 
 * passed by the caller. Last access time and date, are copied to match creation time and date.
 * 
 * @param vbr              pointer to the VBR information struct
 * 
 * @param slot             pointer to struct containing dir entry LBA and sector index
 * 
 * @param name83           array containing a filename in the 8.3 format
 * 
 * @param first_cluster    value of the files first cluster
 * 
 * @param file_size        length of the file in bytes
 * 
 */ 
uint8_t fat32_write_dir_entry(info_vbr_t *vbr, const fat32_dir_slot_t *slot,
                              const char name83[11], uint32_t first_cluster, uint32_t file_size) {
    (void)vbr;
    
    uint8_t raw[32];

    memset(raw, 0, sizeof(raw));
    for (uint8_t i = 0; i < 11; i++) {
        raw[i] = (uint8_t)name83[i];
    }
    raw[0x0B] = ATTR_ARCHIVE;

    uint16_t dos_time = 0;
    uint16_t dos_date = 0;
    fat32_pack_dos_time_date(&dos_time, &dos_date);
    raw[0x0E] = (uint8_t)(dos_time & 0xFF);
    raw[0x0F] = (uint8_t)(dos_time >> 8);
    raw[0x10] = (uint8_t)(dos_date & 0xFF);
    raw[0x11] = (uint8_t)(dos_date >> 8);
    raw[0x12] = raw[0x0E];
    raw[0x13] = raw[0x0F];
    raw[0x16] = raw[0x10];
    raw[0x17] = raw[0x11];
    raw[0x18] = raw[0x10];
    raw[0x19] = raw[0x11];

    raw[0x14] = (uint8_t)((first_cluster >> 16) & 0xFF);
    raw[0x15] = (uint8_t)((first_cluster >> 24) & 0xFF);
    raw[0x1A] = (uint8_t)(first_cluster & 0xFF);
    raw[0x1B] = (uint8_t)((first_cluster >> 8) & 0xFF);
    raw[0x1C] = (uint8_t)(file_size & 0xFF);
    raw[0x1D] = (uint8_t)((file_size >> 8) & 0xFF);
    raw[0x1E] = (uint8_t)((file_size >> 16) & 0xFF);
    raw[0x1F] = (uint8_t)((file_size >> 24) & 0xFF);

    if (sd_read_sector(slot->sector_lba, g_fat32_sector_buf) != SD_OK) {
        return FAT32_WRITE_FILE_ERR;
    }

    memcpy(&g_fat32_sector_buf[slot->entry_index * 32], raw, 32);

    if (sd_write_sector(slot->sector_lba, g_fat32_sector_buf) != SD_OK) {
        return FAT32_WRITE_FILE_ERR;
    }

    return FAT32_SUCCESS;
}



/**
 * Fully creates a new file on the SD card. If a file of the same name exists on the SD card, it 
 * is unconditionally overwritten with the new file data. On a failure before creating the dir entry
 * clusters allocated / written to are rolledback. LFN are truncated to 8.3 Flow: Find file slot->
 * Allocate chain->Write file data->Write dir entry. This function is used only in the tests in
 * file_operations.c, and has no data streaming features.
 * 
 * @param vbr     pointer to the VBR information struct
 * 
 * @param name    pointer to the filename
 * 
 * @param data    pointer to the file data to write
 * 
 * @param size    size of the file in bytes
 * 
 */ 
uint8_t fat32_create_file(info_vbr_t *vbr, const char *name, const uint8_t *data, uint32_t size) {
    char name83[11];
    fat32_name_to_83(name, name83);

    
    fat32_dir_slot_t slot = {0};
    
    uint8_t result = fat32_find_file_slot(vbr, name, &g_dir_scratch, &slot);

    
    if (result == FAT32_SUCCESS) {
        if (g_dir_scratch.first_cluster >= FIRST_VALID_FAT_ENTRY) {
            (void)fat32_free_chain(vbr, g_dir_scratch.first_cluster);
        }
    } else if (result == FAT32_FILE_NOT_FOUND) {
        result = fat32_find_free_dir_slot(vbr, &slot);
        if (result != FAT32_SUCCESS) {
            return result;
        }
    } else {
        return result;
    }

    uint32_t first_cluster = 0;
    result = fat32_write_file(vbr, data, size, &first_cluster);
    if (result != FAT32_SUCCESS) {
        return result;
    }

    result = fat32_write_dir_entry(vbr, &slot, name83, first_cluster, size);
    if (result != FAT32_SUCCESS) {
        return FAT32_CREATE_FILE_ERR;
    }

    return FAT32_SUCCESS;
}




/**
 * Unallocates the clusters linked to the filename, then modifies the 
 * files dir entry so the first byte contains the deleted file marker
 * 
 * @param vbr    pointer to the VBR information struct
 * 
 * @param name    pointer to the filename 
 * 
 */ 
uint8_t fat32_delete_file(info_vbr_t * vbr, const char * name){
    
    if(!vbr || !name || !*name)
    {
        return FAT32_INVALID_PARAM;
    }

    fat32_dir_slot_t slot_to_delete = {0};


    uint8_t result = fat32_find_file_slot(vbr, name, &g_dir_scratch, &slot_to_delete);

    if(result != FAT32_SUCCESS)
    {
        return result;
    }


    if (g_dir_scratch.first_cluster < FIRST_VALID_FAT_ENTRY)
    {
        return FAT32_FILE_OUTSIDE_DATA_RGN_ERR;
    }


    result = fat32_free_chain(vbr, g_dir_scratch.first_cluster);

    if(result != FAT32_SUCCESS)
    {
        return result;
    }


    result = sd_read_sector(slot_to_delete.sector_lba, g_fat32_sector_buf);

    if(result != SD_OK)
    {
        return result;
    }


    uint8_t delete_marker = DEL_ENTRY;

    // Copy the delete marker to the first byte of the directory entry
    memcpy(&g_fat32_sector_buf[slot_to_delete.entry_index * 32], &delete_marker, 1);

    
    result = sd_write_sector(slot_to_delete.sector_lba, g_fat32_sector_buf);

    if(result != SD_OK)
    {
        return result;
    }


    return FAT32_SUCCESS;
}
// Reads the root directory, flashes lights based on error / success
void cluster_read_entry_test(){

    uint16_t led_Orange = PIN('D', 13);
    uint16_t led_Red = PIN('D', 14); 
    uint16_t led_Green = PIN('D', 12);
    uint8_t result = (uint8_t)init_SD();
    if (result != SD_OK) {
        // Init failed -->'result' for specific error code
        // SD_ERR_IDLE (1): Card didn't respond to reset
        // SD_ERR_CMD8 (2): CMD8 failed (voltage or old card)
        // SD_ERR_INIT_TIMEOUT (3): ACMD41 timeout
        
        // Flash red LED in a pattern based on error code
        for (uint8_t i = 0; i < result; i++) {
            gpio_write(PIN('D', 14), true);   // Red on
            for (volatile uint32_t d = 0; d < 500000; d++) {}
            gpio_write(PIN('D', 14), false);  // Red off
            for (volatile uint32_t d = 0; d < 500000; d++) {}
        }
        return;
    }
    
  // Success: Flash green LED once
  flash_led(led_Green);
  

  // Cluster entry read test code
  uint32_t next_cluster;
  uint8_t buffer[512];
  partition_entry_t partition = {0}; //instantiate partition entry with zeroed values
  info_vbr_t vbr_info = {0};
  
  
  result = sd_read_sector(0, buffer); // Parse MBR
  if (result != SD_OK) {
      // Read failed
      for (uint8_t i = 0; i < 5; i++) {
         flash_led(led_Red);
      }
      return;
  }

  result = parse_mbr(buffer, &partition);
  if (result != MBR_VALID_SIGNATURE)
  {
    // Parse failure. Blink red LED twice
    for (uint8_t i = 0; i < 2; i++) {
          flash_led(led_Red);
      }
      return;
  }

  
  result = sd_read_sector(partition.vbr_start, buffer); // Parse VBR lba
  if (result != SD_OK) {
      // Read failed
      for (uint8_t i = 0; i < 5; i++) {
         flash_led(led_Orange);
      }
      return;
  }
  result = parse_vbr(buffer, &vbr_info, partition.vbr_start);
  if (result != VBR_VALID_SIGNATURE)
  {
    // Parse failure. Blink orange LED twice
    for (uint8_t i = 0; i < 2; i++) {
          flash_led(led_Orange);
      }
      return;
  }


  result = fat32_read_entry(&vbr_info, vbr_info.root_dir_cluster, &next_cluster); // Read cluster Entry at Root directory cluster (should be EOF marker)
  if(result != FAT32_READ_SUCCESS){
    flash_led(led_Red);
    return;
  }

  flash_led(led_Green);

  return;
}

// Follows the cluster chain of the first file in the data region.
void follow_cluster_chain_test (){
    uint16_t led_Orange = PIN('D', 13);
    uint16_t led_Red = PIN('D', 14); 
    uint16_t led_Green = PIN('D', 12);
    uint8_t result = (uint8_t)init_SD();
    if (result != SD_OK) {
        // Init failed -->'result' for specific error code
        // SD_ERR_IDLE (1): Card didn't respond to reset
        // SD_ERR_CMD8 (2): CMD8 failed (voltage or old card)
        // SD_ERR_INIT_TIMEOUT (3): ACMD41 timeout
        
        // Flash red LED in a pattern based on error code
        for (uint8_t i = 0; i < result; i++) {
            gpio_write(PIN('D', 14), true);   // Red on
            for (volatile uint32_t d = 0; d < 500000; d++) {}
            gpio_write(PIN('D', 14), false);  // Red off
            for (volatile uint32_t d = 0; d < 500000; d++) {}
        }
        return;
    }
    
  // Success: Flash green LED once
  flash_led(led_Green);
  

  // Cluster entry read test code
  uint8_t buffer[512];
  partition_entry_t partition = {0}; //instantiate partition entry with zeroed values
  info_vbr_t vbr_info = {0};
  
  
  result = sd_read_sector(0, buffer); // Parse MBR
  if (result != SD_OK) {
      // Read failed
      for (uint8_t i = 0; i < 5; i++) {
         flash_led(led_Red);
      }
      return;
  }

  result = parse_mbr(buffer, &partition);
  if (result != MBR_VALID_SIGNATURE)
  {
    // Parse failure. Blink red LED twice
    for (uint8_t i = 0; i < 2; i++) {
          flash_led(led_Red);
      }
      return;
  }

  
  result = sd_read_sector(partition.vbr_start, buffer); // Parse VBR
  if (result != SD_OK) {
      // Read failed
      for (uint8_t i = 0; i < 5; i++) {
         flash_led(led_Orange);
      }
      return;
  }
  result = parse_vbr(buffer, &vbr_info, partition.vbr_start);
  if (result != VBR_VALID_SIGNATURE)
  {
    // Parse failure. Blink orange LED twice
    for (uint8_t i = 0; i < 2; i++) {
          flash_led(led_Orange);
      }
      return;
  }

  uint32_t data_region_cluster_head = vbr_info.data_sector / vbr_info.sectors_per_cluster;
  uint32_t chain[256];
  uint32_t chain_length;
  result = fat32_follow_cluster_chain(data_region_cluster_head, &vbr_info, chain, &chain_length);
  if(result != FAT32_CLUSTER_MAP_SUCCESS){
    flash_led(led_Red);
    return;
  }

  flash_led(led_Green);
  for (uint32_t i = 0; i < chain_length; i++)
  {
    uart_write_hex32(chain[i]);
    uart_write_string("\r\n");
  }
  
  uint32_t file_size = chain_length * vbr_info.sectors_per_cluster * vbr_info.bytes_per_sector;

  uart_write_string("File Size In Bytes: ");
  uart_write_hex32(file_size);
  
  

  return;
}

void read_root_dir_test(){
    uart_write_string("---read root dir test start---\r\n");
    uint16_t led_Orange = PIN('D', 13);
    uint16_t led_Red = PIN('D', 14); 
    uint16_t led_Green = PIN('D', 12);


    uint8_t result = (uint8_t)init_SD();
    if (result != SD_OK) {
        // Init failed -->'result' for specific error code
        // SD_ERR_IDLE (1): Card didn't respond to reset
        // SD_ERR_CMD8 (2): CMD8 failed (voltage or old card)
        // SD_ERR_INIT_TIMEOUT (3): ACMD41 timeout
        
        // Flash red LED in a pattern based on error code
        for (uint8_t i = 0; i < result; i++) {
            gpio_write(PIN('D', 14), true);   // Red on
            for (volatile uint32_t d = 0; d < 500000; d++) {}
            gpio_write(PIN('D', 14), false);  // Red off
            for (volatile uint32_t d = 0; d < 500000; d++) {}
        }
        return;
    }
    
  // Success: Flash green LED once
  flash_led(led_Green);
  uart_write_string("SD card intiliazed\r\n");

  // Cluster entry read test code
  partition_entry_t partition = {0}; //instantiate partition entry with zeroed values
  info_vbr_t vbr_info = {0};
  
  
  result = sd_read_sector(0, g_fat32_sector_buf); // Parse MBR
  if (result != SD_OK) {
      // Read failed
      for (uint8_t i = 0; i < 5; i++) {
         flash_led(led_Red);
      }
      return;
  }
  uart_write_string("Sector 0 read\r\n");

  result = parse_mbr(g_fat32_sector_buf, &partition);
  if (result != MBR_VALID_SIGNATURE)
  {
    // Parse failure. Blink red LED twice
    for (uint8_t i = 0; i < 2; i++) {
          flash_led(led_Red);
      }
      return;
  }
  uart_write_string("MBR parsed\r\n");
  
  result = sd_read_sector(partition.vbr_start, g_fat32_sector_buf); // Parse VBR
  if (result != SD_OK) {
      // Read failed
      for (uint8_t i = 0; i < 5; i++) {
         flash_led(led_Orange);
      }
      return;
  }
  result = parse_vbr(g_fat32_sector_buf, &vbr_info, partition.vbr_start);
  if (result != VBR_VALID_SIGNATURE)
  {
    // Parse failure. Blink orange LED twice
    for (uint8_t i = 0; i < 5; i++) {
          flash_led(led_Orange);
      }
      return;
  }
  uart_write_string("VBR parsed\r\n");
  static fat32_dir_entry_t entries[32];
  uint32_t num_entries = 0;
  result = fat32_read_root_dir(&vbr_info, entries, 32, &num_entries);

  if(result == FAT32_SUCCESS){
    for (uint8_t i = 0; i < 10; i++) {
          flash_led(led_Green);
    }
  }
  uart_write_string("Root directory read\r\n");
  uart_write_string("\r\n");
  uart_write_string("\r\n");

  for (uint32_t i = 0; i < num_entries; i++)
  {
    uart_write_string("--- New Entry ---\r\n");
    uart_write_string("file name: ");
    uart_write_string(entries[i].long_filename);
    uart_write_string("\r\n");

    uart_write_string("file size: ");
    uart_write_hex32(entries[i].file_size);
    uart_write_string("\r\n");

    uart_write_string("first cluster: ");
    uart_write_hex32(entries[i].first_cluster);
    uart_write_string("\r\n");


    uart_write_string("\r\n");
    uart_write_string("\r\n");

    flash_led(led_Orange);

  }

  flash_led(led_Green);
  
}
