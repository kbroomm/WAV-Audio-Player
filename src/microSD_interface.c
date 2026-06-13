#include "gpio.h"
#include "spi.h"
#include "controller_regs.h"
#include "microSD_interface.h"
#include "systick.h"
#include "uart.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define SD_INIT_ATTEMPTS 3U
#define SD_POWER_ON_CLOCKS 20U
#define SECTOR_SIZE 512U


static uint8_t card_type = SD_CARD_TYPE_UNKNOWN;

/**
 * Asserts chip select low and sends a dummy byte to begin an SD SPI transaction
 * 
 */
void call_sd (void){
    gpio_write(CS_PIN, LOW); // Intiate data transfer
    transfer_SPI(0xFF); // Dummy byte --> begin sd write
}

/**
 * Deasserts chip select and sends a dummy byte to complete the SD SPI transaction
 * 
 */
void hangup_sd (void){
    gpio_write(CS_PIN, HIGH); // End data transfer
    transfer_SPI(0xFF); // Dummy byte --> completes pending operations
}

/**
 * Helper function that clocks dummy bytes until the SD card returns 0xFF ready,
 * or a timeout occurs
 * 
 */
static bool sd_wait_for_ready(void) {
    uint16_t timeout = 0xFFFF;
    while (transfer_SPI(0xFF) != 0xFF && timeout--);

    if (timeout == 0x00){
        return false;
    }

    return true;
}

/**
 * Sends the SD power-on clock sequence with CS high and SPI at slow speed.
 * Used after boot or card insertion when supply voltage is above 2.2V
 * 
 */
void power_on (void){
    spi_set_speed_slow();
    hangup_sd();

    // Send at least 74 clock pulses (74 bits) with high CS
    for (uint8_t i = 0; i < SD_POWER_ON_CLOCKS; i++){
        transfer_SPI(0xFF); // Dummy byte
    }
}

/**
 * Helper function that sends count dummy clock bytes with CS deasserted
 * 
 * @param count    number of 0xFF bytes to clock
 * 
 */
static void sd_send_clock_bytes(uint8_t count) {
    hangup_sd();

    for (uint8_t i = 0; i < count; i++) {
        transfer_SPI(0xFF);
    }
}

/**
 * Performs a single SD initialization attempt: CMD0 reset, CMD8 voltage check,
 * ACMD41 initialization loop, and CMD58 OCR read to detect card type
 * 
 * @param timeout    pointer to the ACMD41 retry counter decremented on each attempt
 * 
 */
static uint8_t sd_init_once(uint16_t *timeout) {
    uint8_t response;
    uint8_t ocr[4];

    card_type = SD_CARD_TYPE_UNKNOWN;

    power_on();

    call_sd();
    response = sd_cmd(CMD0, 0); // Reset card to idle state

    if(response != R1_IDLE_STATE){
        hangup_sd();
        return SD_ERR_IDLE;
    }

    for (volatile uint32_t d = 0; d < 100000; d++) {} // Delay between commands

    response = sd_cmd(CMD8, 0x1AA); // Checks operating voltage levels
    if (response == R1_IDLE_STATE)
    {
        for (uint8_t i = 0; i < 4; i++) {
            ocr[i] = transfer_SPI(0xFF);
        }

        if(ocr[2] == 0x01 && ocr[3] == 0xAA){
            do {
                response = sd_acmd(ACMD41, 0x40000000);
                if ((*timeout)-- == 0U)
                {
                    hangup_sd();
                    return SD_ERR_INIT_TIMEOUT;
                }
            } while(response != R1_READY);

            response = sd_cmd(CMD58, 0x00000000);
            for (uint8_t i = 0; i < 4; i++) {
                ocr[i] = transfer_SPI(0xFF);
            }

            if (ocr[0] & 0x40) {
                card_type = SD_CARD_TYPE_SDXC;
            } else {
                card_type = SD_CARD_TYPE_SDSC;
                sd_cmd(CMD16, 0x00000200);
            }
        } else {
            hangup_sd();
            return SD_ERR_CMD8;
        }
    } else {
        hangup_sd();
        return SD_ERR_CMD8;
    }

    hangup_sd();
    spi_set_speed_fast();
    return SD_OK;
}

/**
 * Sends a six byte SD command frame over SPI and waits for an R1 response
 * 
 * @param cmd    SD command index
 * 
 * @param arg    32 bit command argument
 * 
 */
uint8_t sd_cmd (uint8_t cmd, uint32_t arg){

    uint8_t CRC = 0xFF; // ignored by SD card (Except for CMD0 and CMD8)

    if(cmd == CMD0) CRC = 0x95;
    if(cmd == CMD8) CRC = 0x87;

    sd_wait_for_ready();

    
    // Six byte command frame

    //                 |-------| --> cmd bits
    // Byte 5 --> 0b 01 xx xxxx 
    transfer_SPI(0x40 | cmd); // 0x40 --> 0b 01 00 0000

    // Bytes 4-1
    // Break arg into 1 byte segments
    transfer_SPI( (uint8_t)(arg >> 24) );
    transfer_SPI( (uint8_t)(arg >> 16) );
    transfer_SPI( (uint8_t)(arg >>  8) );
    transfer_SPI( (uint8_t)(arg));

    // Byte 0
    transfer_SPI(CRC);

    // To prevent an infinite loop we try a finite number of attempts for an R1 response

    uint8_t response;
    uint8_t attempts = 10;
    // When R1 response occurs the MSB bit of response will be 0 --> 0x1000 0000 (0x80) & 0xxx xxxx = 0 --> loop breaks
    do { response = transfer_SPI(0xFF);}while ((0x80 & response) && --attempts); 
    
    return response; // Returns 0xFF only on timeout

}

/**
 * Sends CMD55 followed by the requested application specific command
 * 
 * @param acmd    application command index
 * 
 * @param arg     32 bit command argument
 * 
 */
uint8_t sd_acmd(uint8_t acmd, uint32_t arg){
    
    sd_cmd(CMD55,0);
    return sd_cmd(acmd, arg);

}
/**
 * Configures an LED pin as output, toggles it on briefly, then off
 * 
 * @param led    pin identifier for the LED to flash
 * 
 */
void flash_led (uint16_t led){
    gpio_set_mode(led, GPIO_MODE_OUTPUT);
    gpio_write(led, true);
    for (volatile uint32_t d = 0; d < 500000; d++) {}
    gpio_write(led, false);
    for (volatile uint32_t d = 0; d < 500000; d++) {}
}

/**
 * Helper function that sends two dummy CRC bytes after a data block transfer
 * 
 */
static inline void sd_send_dummy_crc(void){
    transfer_SPI(SD_CRC_BYTE);
    transfer_SPI(SD_CRC_BYTE);
}

/**
 * Initializes the SD card with power-on delay and up to SD_INIT_ATTEMPTS retries.
 * Configures systick for startup timing
 * 
 */
uint8_t init_SD (void){
    uint8_t response = SD_ERR_IDLE;
    uint16_t timeout = 0xFFFF;

    systick_init(18750);       // Tick every 1 ms; 18.75 MHz / 1000
    sd_send_clock_bytes(SD_POWER_ON_CLOCKS);

    uint32_t timer = 0, period = 1250;
    while(!timer_expired(&timer, period, s_ticks)); // Delay 1250 ms for SD startup

    for (uint8_t attempt = 0; attempt < SD_INIT_ATTEMPTS; attempt++) {
        timeout = 0xFFFF;
        response = sd_init_once(&timeout);
        if (response == SD_OK) {
            return SD_OK;
        }

        hangup_sd();
        sd_send_clock_bytes(SD_POWER_ON_CLOCKS);
        for (volatile uint32_t d = 0; d < 100000; d++) {}
    }

    return response;
}
/**
 * Returns the detected SD card type set during initialization
 * 
 */
uint8_t sd_get_card_type(void) {
    return card_type;
}

/**
 * Helper function that reads a 512 byte sector payload using SPI DMA,
 * falling back to polled byte transfers on DMA failure
 * 
 * @param buffer    pointer to the 512 byte destination buffer
 * 
 */
static void sd_read_sector_payload(uint8_t *buffer) {
    if (spi_dma_exchange(NULL, buffer, 512U) != 0U) {
        for (uint16_t i = 0; i < 512U; i++) {
            buffer[i] = transfer_SPI(0xFF);
        }
    }
}

/**
 * Helper function that writes a 512 byte sector payload using SPI DMA,
 * falling back to polled byte transfers on DMA failure
 * 
 * @param buffer    pointer to the 512 byte source buffer
 * 
 */
static void sd_write_sector_payload(const uint8_t *buffer) {
    if (spi_dma_exchange(buffer, NULL, 512U) != 0U) {
        for (uint16_t i = 0; i < 512U; i++) {
            transfer_SPI(buffer[i]);
        }
    }
}

/**
 * Reads a single 512 byte sector from the SD card using CMD17.
 * Uses sector addressing for SDHC/SDXC and byte addressing for SDSC
 * 
 * @param sector     logical sector index to read
 * 
 * @param buffer     pointer to the 512 byte destination buffer
 * 
 */
uint8_t sd_read_sector(uint32_t sector, uint8_t *buffer){
    uint8_t response;
    uint16_t timeout;

    call_sd();

    if (sd_get_card_type() == SD_CARD_TYPE_SDHC || sd_get_card_type() == SD_CARD_TYPE_SDXC)
    {
        // High capacity / Extended capacity cards use direct sector reference
        response = sd_cmd(CMD17, sector);
    }
    else{
        // Low capacity cards use byte access
        response = sd_cmd(CMD17, sector*512);
    }
    
    if (response != 0) {
        hangup_sd();
    }


    timeout = 0xFFFF;
    do {
        response = transfer_SPI(0xFF);
        if (timeout-- == 0) {
            hangup_sd();
            return SD_ERR_READ_TIMEOUT;  // Timeout waiting for data
        }
    } while (response != 0xFE);
    
    // Read 512 bytes of data
    sd_read_sector_payload(buffer);


    // Read 2-byte CRC (we ignore it in SPI mode, but must read it)
    transfer_SPI(0xFF);
    transfer_SPI(0xFF);
    
    hangup_sd();
    return SD_OK; // Success
    
}

/**
 * Writes a single 512 byte sector to the SD card using CMD24 and waits for
 * the card to return ready after the data response
 * 
 * @param sector     logical sector index to write
 * 
 * @param buffer     pointer to the 512 byte source buffer
 * 
 */
uint8_t sd_write_sector(uint32_t sector, const uint8_t *buffer) {
    uint8_t response;
    uint16_t timeout;

    call_sd();

    if (sd_get_card_type() == SD_CARD_TYPE_SDHC || sd_get_card_type() == SD_CARD_TYPE_SDXC) {
        response = sd_cmd(CMD24, sector);
    } else {
        response = sd_cmd(CMD24, sector * 512);
    }


    if (response != 0) { // No R1 flags set in response if the response is 0
        hangup_sd();
        return SD_ERR_WRITE_CMD;
    }

    transfer_SPI(DATA_TOKEN_CMD_24); // Start data transfer with write token

    // Send data buffer
    sd_write_sector_payload(buffer);

    sd_send_dummy_crc(); // Finish transfer


    // Check for data response frame error flags
    // for a successful write the status bits will be 010
    response = transfer_SPI(0xFF);
    if ((response & 0x1FU) != 0x05U) {
        hangup_sd();
        return SD_ERR_WRITE_DATA;
    }

    /* 
    Data Response trails a busy flag, 
    We must halt any additional commands
    until a high response is recieved
    */
    timeout = 0xFFFF;
    do {
        response = transfer_SPI(0xFF);
        if (response == 0xFF) {
            break;
        }
        if (timeout-- == 0) {
            hangup_sd();
            return SD_ERR_WRITE_BUSY;
        }
    } while (1);

    hangup_sd();
    return SD_OK;
}


/**
 * Sends ACMD23 to preclear the amount of 512 blocks we wish to clear, then continously sends
 * 512 byte data packets with CMD25 to write to those blocks. The memory written must be sequential
 * so writting across fragmented storage with a single sd_write_sectors call is impossible
 * 
 * @param starting_sector    The first sector in the sequential multi-write
 * 
 * @param write_buf          pointer to the data thats written to the SD card
 * 
 * @param num_sectors        The number of sectors to be written to
 * 
 * @note num_sectors is passed as uint32_t, but can only be at maximum a 23 bit integer
 */ 
uint8_t sd_write_sectors(uint32_t starting_sector, const uint8_t *data_buf, uint32_t num_sectors){

    if (num_sectors == 0){
        return SD_OK;
    }

    if(num_sectors == 1){
       return sd_write_sector(starting_sector, data_buf);
    }


   
    call_sd();

    // ACMD23 is an optional optimization, its failure is not fatal
    if(sd_acmd(ACMD23, num_sectors) != SD_OK) {} 

    
    uint8_t r1_resp = sd_cmd(CMD25, starting_sector);
    
    if(r1_resp != R1_READY){

        hangup_sd();
        return SD_ERR_WRITE_CMD;
    }

    transfer_SPI(0xFF); // One byte is needed between CMD25 and data
    

    const uint8_t * src = data_buf;
    for (uint32_t block = 0; block < num_sectors; block++, src += SECTOR_SIZE){

        // Send data token
        transfer_SPI(DATA_TOKEN_CMD_25);

        // Any rx value written is discarded
        uint8_t rx_scratch[SECTOR_SIZE];

        spi_dma_exchange(src, rx_scratch, (uint16_t)SECTOR_SIZE);

        sd_send_dummy_crc();

        r1_resp = transfer_SPI(0xFF) & DATA_RESP_MASK;

        switch (r1_resp) {

            case DATA_ACCEPTED_CODE:
            break;

            case DATA_REJECTED_CRC_CODE:
                hangup_sd();
                return SD_ERR_CRC;
            break;

            default : 
                hangup_sd();
                return SD_ERR_WRITE_DATA;
            break;
        }

        if(!sd_wait_for_ready()){
            hangup_sd();
            return SD_ERR_WRITE_TIMEOUT;
        }
    }
    
    transfer_SPI(CMD_25_STOP_TRAN);
    transfer_SPI(0xFF);


    if(!sd_wait_for_ready()){
        hangup_sd();
        return SD_ERR_WRITE_TIMEOUT;
    }

    hangup_sd();
    return SD_OK;
}



/**
 * Reads num_sectors consecutive 512 byte sectors using CMD18 multi-block read.
 * Sends CMD12 to stop transmission when complete
 * 
 * @param starting_sector    first sector in the sequential multi-read
 * 
 * @param data_buf           pointer to the destination buffer
 * 
 * @param num_sectors        number of sectors to read
 * 
 */
uint8_t sd_read_sectors(uint32_t starting_sector, uint8_t *data_buf, uint32_t num_sectors){


    if (num_sectors == 0){
        return SD_OK;
    }

    if(num_sectors == 1){
       return sd_read_sector(starting_sector, data_buf);
    }

    call_sd();

    uint8_t r1_resp;
    if (sd_get_card_type() == SD_CARD_TYPE_SDHC || sd_get_card_type() == SD_CARD_TYPE_SDXC) {
        r1_resp = sd_cmd(CMD18, starting_sector);
    } else {
        r1_resp = sd_cmd(CMD18, starting_sector * 512);
    }

    if (r1_resp != R1_READY)
    {
        hangup_sd();
        return SD_ERR_READ_CMD;
    }


    uint8_t * src = data_buf;
    for (uint32_t sectors_read = 0; sectors_read < num_sectors; sectors_read++, src += SECTOR_SIZE)
    {
        uint16_t timeout = 0xFFFF;
        while (transfer_SPI(0xFF) != DATA_TOKEN_CMD_17_18) {

            if (timeout == 0)
            {
                hangup_sd();
                return SD_ERR_READ_TIMEOUT;
            }

            timeout--;
        }

        if(spi_dma_exchange(NULL, src, (uint16_t)SECTOR_SIZE) != SPI_DMA_OK){
            
            return SD_ERR_READ_CMD;
        }

        sd_send_dummy_crc();
    }


    sd_cmd(CMD12, 0);

    if (!sd_wait_for_ready())
    {
        hangup_sd();
        return SD_ERR_READ_TIMEOUT;
    }

    hangup_sd();
    return SD_OK;
}

/**
 * Basic test that initializes the SD card, reads sector 0, checks the boot signature,
 * and dumps sector data over UART with LED status indication
 * 
 */
void sd_test_basic(void) {
    uint8_t buffer[512];
    uint8_t result;
    
    uint16_t led_Orange = PIN('D', 13); // Orange LED
    uint16_t led_Blue = PIN('D', 15); // Blue LED
    uint16_t led_Red = PIN('D', 14); // Red LED
    uint16_t led_Green = PIN('D', 12); // Green LED

    gpio_set_mode(led_Orange, GPIO_MODE_OUTPUT);
    gpio_set_mode(led_Blue, GPIO_MODE_OUTPUT);  
    gpio_set_mode(led_Red, GPIO_MODE_OUTPUT);
    gpio_set_mode(led_Green, GPIO_MODE_OUTPUT);
    // Test 1: Initialize SD card
    result = (uint8_t)init_SD();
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
    gpio_write(PIN('D', 12), true);   // Green on
    for (volatile uint32_t d = 0; d < 1000000; d++) {}
    gpio_write(PIN('D', 12), false);  // Green off
    
    // Small delay before read
    for (volatile uint32_t d = 0; d < 1000000; d++) {}
    
    // Test 2: Read sector 0 (MBR/Boot Sector)
    result = sd_read_sector(0, buffer);
    if (result != SD_OK) {
        // Read failed
        // Flash red LED rapidly
        for (uint8_t i = 0; i < 5; i++) {
            gpio_write(PIN('D', 14), true);
            for (volatile uint32_t d = 0; d < 200000; d++) {}
            gpio_write(PIN('D', 14), false);
            for (volatile uint32_t d = 0; d < 200000; d++) {}
        }
        return;
    }
    
    // Test 3: Check for valid boot sector signature (0x55AA at bytes 510-511)
    if (buffer[510] == 0x55 && buffer[511] == 0xAA) {
        // SUCCESS! Valid boot sector found
        // Flash green LED 3 times
        for (uint8_t i = 0; i < 3; i++) {
            gpio_write(PIN('D', 12), true);
            for (volatile uint32_t d = 0; d < 300000; d++) {}
            gpio_write(PIN('D', 12), false);
            for (volatile uint32_t d = 0; d < 300000; d++) {}
            
        }
        
        // Flash blue LED to indicate SDXC detected
        if (card_type == SD_CARD_TYPE_SDXC) {
            gpio_write(PIN('D', 15), true);  // Blue on
            for (volatile uint32_t d = 0; d < 2000000; d++) {}
            gpio_write(PIN('D', 15), false);
        }
        
        uart_write_string("\r\n=== Sector 0 Data ===\r\n");
        uart_print_buffer(buffer, 512);
        uart_write_string("\r\n=== End of Sector ===\r\n");
    } else {
        // Invalid signature - unexpected
        // Flash orange LED
        gpio_write(PIN('D', 13), true);
        for (volatile uint32_t d = 0; d < 2000000; d++) {}
        gpio_write(PIN('D', 13), false);
    }

    result = sd_read_sector(93750 , buffer);
    uart_write_string("\r\n=== Sector 93750 --> Root directory ===\r\n");
    uart_print_buffer(buffer, 512);
    uart_write_string("\r\n=== End of Sector ===\r\n");
    return;
    
}

