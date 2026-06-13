#ifndef MICROSD_INTERFACE_H
#define MICROSD_INTERFACE_H

#include <inttypes.h>
#include <stdbool.h>


// Definitions from ELM--CHAN documentation

// Commands
#define CMD0 0 // GO_IDLE_STATE --> Reset SD card
#define CMD8 8 // SEND_IF_COND --> Check voltage range
#define CMD16 16 // SET_BLOCKLEN --> Change R/W block size
#define CMD17 17 // READ_SINGLE_BLOCK --> Read 512 byte sector
#define CMD18 18 // READ_MULTIPLE_BLOCK
#define CMD12 12 // STOP_TRANSMISSION
#define CMD24 24 // WRITE_SINGLE_BLOCK --> Write 512 byte sector
#define CMD55 55 // APP_CMD --> Prefix for application-specific commands
#define CMD58 58 // READ_OCR --> Read Operating Conditions Register
#define CMD25 25 // WRITE_MULTIPLE_BLOCK
#define ACMD41 41 // SD_SEND_OP_COND --> Initialize card
#define ACMD23 23 // SET_WR_BLOCK_ERASE_COUNT



// R1 response bits
#define R1_IDLE_STATE 0x01
#define R1_READY 0x00


// Error codes
#define SD_OK 0 // Proper boot
#define SD_ERR_IDLE 1 // Failed at CMD0
#define SD_ERR_CMD8 2 // Failed at CMD8
#define SD_ERR_INIT_TIMEOUT 3 // SD took to long to intialize; process terminated
#define SD_ERR_READ_CMD 4 // Failed to read response 
#define SD_ERR_READ_TIMEOUT 5 // Response took to long; process terminated
#define SD_ERR_WRITE_CMD 6    // CMD24 returned non-zero R1
#define SD_ERR_WRITE_DATA 7   // Card rejected data token (CRC/write error)
#define SD_ERR_WRITE_BUSY 8   // Card stayed busy after write
#define SD_ERR_CRC 9 // Data rejected due to CRC error
#define SD_ERR_WRITE_TIMEOUT 10

#define SD_CARD_TYPE_UNKNOWN 0
#define SD_CARD_TYPE_SDSC 1  // Standard capacity (<2GB)
#define SD_CARD_TYPE_SDHC 2  // High capacity (2GB--32GB)
#define SD_CARD_TYPE_SDXC 3  // Extended capacity (32GB--2TB)


#define DATA_TOKEN_CMD_24 0xFE // In big endian format
#define DATA_TOKEN_CMD_25 0xFC
#define DATA_TOKEN_CMD_17_18 0xFE
#define SD_CRC_BYTE 0xFF
#define CMD_25_STOP_TRAN 0xFD

#define DATA_RESP_MASK 0x1F
#define DATA_ACCEPTED_CODE 0x05
#define DATA_REJECTED_CRC_CODE 0x0B




void call_sd (void);
void hangup_sd (void);
void power_on (void);
uint8_t sd_cmd (uint8_t cmd, uint32_t arg);
uint8_t sd_acmd(uint8_t acmd, uint32_t arg);
uint8_t init_SD (void);
uint8_t sd_get_card_type(void);
uint8_t sd_read_sector(uint32_t sector, uint8_t *buffer);
uint8_t sd_write_sector(uint32_t sector, const uint8_t *buffer);
uint8_t sd_write_sectors(uint32_t starting_sector, const uint8_t *data_buf, uint32_t num_sectors);
uint8_t sd_read_sectors(uint32_t starting_sector, uint8_t *data_buf, uint32_t num_sectors);
void sd_test_basic(void) ;
void flash_led (uint16_t led);


#endif