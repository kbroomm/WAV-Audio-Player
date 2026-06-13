
#include "controller_regs.h"
#include "gpio.h"
#include "spi.h"
#include <stddef.h>
#include <stdbool.h>



static uint8_t spi_dma_pad[SPI_DMA_BLOCK_SIZE];
static bool spi_dma_pad_ready = false;

/**
 * Helper function that fills the SPI DMA pad buffer with 0xFF bytes up to len
 * 
 * @param len    number of pad bytes required
 * 
 */
static void spi_dma_fill_pad(uint16_t len) {
    if (!spi_dma_pad_ready || (len > SPI_DMA_BLOCK_SIZE)) {
        for (uint16_t i = 0; i < len; i++) {
            spi_dma_pad[i] = 0xFFU;
        }
        spi_dma_pad_ready = true;
    }
}

/**
 * Helper function that sets the SPI1 baud rate prescaler in CR1
 * 
 * @param br    prescaler value written to the BR field
 * 
 */
static void spi_set_prescaler(uint8_t br) {
    SPI1->CR1 &= ~(7U << 3);
    SPI1->CR1 |= ((uint32_t)br << 3);
}

/**
 * Sets SPI1 to slow clock speed used during SD card initialization
 * 
 */
void spi_set_speed_slow(void) {
    spi_set_prescaler(SPI_SPEED_SLOW);
}

/**
 * Sets SPI1 to fast clock speed used for normal SD data transfers
 * 
 */
void spi_set_speed_fast(void) {
    spi_set_prescaler(SPI_SPEED_FAST);
}

/**
 * Helper function that waits for SPI1 to finish transmitting and drains the RX FIFO
 * 
 */
static void spi_flush(void) {
    while ((SPI1->SR & BIT(7)) != 0U);

    while ((SPI1->SR & BIT(0)) != 0U) {
        (void)SPI1->DR;
    }

    if ((SPI1->SR & BIT(6)) != 0U) {
        (void)SPI1->DR;
        (void)SPI1->SR;
    }
}

/**
 * Helper function that disables SPI1 and DMA2 TX/RX streams, waits for disable,
 * clears transfer complete flags, and flushes the SPI FIFO
 * 
 */
static void spi_dma_stop(void) {
    SPI1->CR2 &= ~((0x1U << SPI_TXDMAEN_POS) | (0x1U << SPI_RXDMAEN_POS));

    DMA2->stream[SPI1_DMA_RX_STREAM].SCR &= ~(0x1U << EN_POS);
    DMA2->stream[SPI1_DMA_TX_STREAM].SCR &= ~(0x1U << EN_POS);

    while (((DMA2->stream[SPI1_DMA_RX_STREAM].SCR | DMA2->stream[SPI1_DMA_TX_STREAM].SCR) & BIT(EN_POS)) != 0U);

    DMA2->LIFCR = ((0x1U << CTCIF0_POS) | (0x1U << CTCIF3_POS));
    spi_flush();
}

/**
 * Helper function that polls DMA2 transfer complete flags for both SPI streams
 * until both are set or timeout expires
 * 
 * @param timeout    number of poll iterations before giving up
 * 
 */
static bool spi_dma_wait_tc(uint32_t timeout) {
    while (timeout-- != 0U) {
        if ((DMA2_TCIF0_FLAG() != 0U) && (DMA2_TCIF3_FLAG() != 0U)) {
            return true;
        }
    }

    return false;
}




/**
 * Enables the SPI1 peripheral clock on APB2
 * 
 */
void init_SPI_Clocks (void) {

    RCC->APB2ENR |= BIT(12); // Enable SPI1 Clock

    // GPIO Clocks configured upon mode set (in gpio_set_mode())
}

/**
 * Configures SPI1 MOSI, MISO, and SCK for alternate function mode 5,
 * CS as GPIO output, and sets SPI pins to high speed
 * 
 */
void config_Pin_af (void){

    uint16_t Pin_SPI1_MOSI = PIN('A', 7);
    uint16_t Pin_SPI1_MISO = PIN('A', 6);
    uint16_t Pin_SPI1_SCK  = PIN('A', 5);
    uint16_t Pin_SPI1_CS   = PIN('A', 4);


    gpio_set_mode(Pin_SPI1_MOSI,GPIO_MODE_AF);
    gpio_set_mode(Pin_SPI1_MISO,GPIO_MODE_AF);
    gpio_set_mode(Pin_SPI1_SCK,GPIO_MODE_AF);
    gpio_set_mode(Pin_SPI1_CS,GPIO_MODE_OUTPUT);

    uint8_t SPI1_af = 5; // 0b0101

    gpio_set_af(Pin_SPI1_MOSI, SPI1_af);
    gpio_set_af(Pin_SPI1_MISO, SPI1_af);
    gpio_set_af(Pin_SPI1_SCK, SPI1_af);

    // Set SPI pins to high speed
    GPIO(PINBANK(Pin_SPI1_MOSI))->OSPEEDR |= ((0x2U << GPIOA_OSPEEDR_4_POS)
                                             |(0x2U << GPIOA_OSPEEDR_5_POS)
                                             |(0x2U << GPIOA_OSPEEDR_6_POS)
                                             |(0x2U << GPIOA_OSPEEDR_7_POS)
                                             );

    gpio_write(Pin_SPI1_CS, HIGH); // Initialize CS high
    
}


/**
 * Clears and configures SPI1 for 8 bit master full duplex mode with software
 * slave select and fast prescaler, then enables the peripheral
 * 
 */
void config_SPI (void){
    // Cleared Bits 
    SPI1->CR1 &= ~(BIT(15) // Full duplex mode --> 2 line unidirectional
                  |BIT(13) // Disable hardware CRC claclulation
                  |BIT(11) // Set 8 Bit transmission/reception
                  |BIT(10) // Disbale RX only --> Full Duplex enabled
                  |BIT(7) // MSB transmitted first
                  |(7U << 3) //Reset bits that set Baud Rate (BR)
                  |BIT(1) // CPOL == 0
                  |BIT(0) // CPHA == 0
                  );

    
    // Set Bits 
    // Bit 6 (Enable SPI) should be set last in config to avoid errors
    SPI1->CR1 |= (BIT(9) // Enable software slave managment
                 |BIT(8) // Internal slave select
                 |(SPI_SPEED_FAST << 3) // fpclk / 32 for data transfers
                 |BIT(2) // Master mode for MCU
                 );


    // Clear Bits
    SPI1->CR2 &= ~(BIT(7) // Disable TX interupt Buffer
                  |BIT(6) // Disable RX interupt Buffer
                  |BIT(5) // Disable error interupt
                  |BIT(4) // Motorola mode
                  |BIT(1) // Disable Direct Memory Access (DMA) TX buffer
                  |BIT(0) // Disable DMA RX buffer
                  );

    SPI1->CR1 |= BIT(6); // Enable SPI
}

/**
 * Enables DMA2 and configures paired RX and TX streams for SPI1 full duplex DMA
 * 
 */
void config_spi_dma(void){

    RCC->AHB1ENR |= (0x1U << DMA2EN_POS); // Enable DMA2 clk

    DMA2->stream[SPI1_DMA_RX_STREAM].SCR &= ~(SPI_RX_SCR_CLR_MASK);
    DMA2->stream[SPI1_DMA_TX_STREAM].SCR &= ~(SPI_TX_SCR_CLR_MASK);

    // RX stream: peripheral to memory
    DMA2->stream[SPI1_DMA_RX_STREAM].SCR |= ((SPI1_DMA_CHSEL << CHSEL_POS)
                                     |(0x0U << MBURST_POS)
                                     |(0x0U << PBURST_POS)
                                     |(0x0U << PL_POS)
                                     |(0x0U << PINCOS_POS)
                                     |(0x0U << MSIZE_POS)
                                     |(0x0U << PSIZE_POS)
                                     |(0x1U << MINC_POS)
                                     |(0x0U << PINC_POS)
                                     |(0x0U << CIRC_POS)
                                     |(0x0U << DIR_POS)
                                     |(0x0U << PFCTRL_POS)
                                     |(0x0U << TCIE_POS)
                                     |(0x0U << HTIE_POS)
                                     |(0x0U << TEIE_POS)
                                     |(0x0U << DMEIE_POS)
                                     |(0x0U << EN_POS));

    // TX stream: memory to peripheral
    DMA2->stream[SPI1_DMA_TX_STREAM].SCR |= ((SPI1_DMA_CHSEL << CHSEL_POS)
                                     |(0x0U << MBURST_POS)
                                     |(0x0U << PBURST_POS)
                                     |(0x0U << PL_POS)
                                     |(0x0U << PINCOS_POS)
                                     |(0x0U << MSIZE_POS)
                                     |(0x0U << PSIZE_POS)
                                     |(0x1U << MINC_POS)
                                     |(0x0U << PINC_POS)
                                     |(0x0U << CIRC_POS)
                                     |(0x1U << DIR_POS)
                                     |(0x0U << PFCTRL_POS)
                                     |(0x0U << TCIE_POS)
                                     |(0x0U << HTIE_POS)
                                     |(0x0U << TEIE_POS)
                                     |(0x0U << DMEIE_POS)
                                     |(0x0U << EN_POS));

    DMA2->stream[SPI1_DMA_RX_STREAM].SPAR = (uint32_t)(&SPI1->DR);
    DMA2->stream[SPI1_DMA_TX_STREAM].SPAR = (uint32_t)(&SPI1->DR);
}

/**
 * Performs a simultaneous SPI TX/RX transfer of len bytes using DMA2.
 * NULL tx or rx pointers use an internal 0xFF pad buffer
 * 
 * @param tx     pointer to the transmit buffer, or NULL to send 0xFF
 * 
 * @param rx     pointer to the receive buffer, or NULL to discard RX data
 * 
 * @param len    number of bytes to exchange
 * 
 */
uint8_t spi_dma_exchange(const uint8_t *tx, uint8_t *rx, uint16_t len){

    const uint8_t *tx_buf = tx;
    uint8_t *rx_buf = rx;

    if (len == 0U) {
        return SPI_DMA_OK;
    }

    if (((tx_buf == NULL) || (rx_buf == NULL)) && (len > SPI_DMA_BLOCK_SIZE)) {
        return SPI_DMA_ERR;
    }

    if (tx_buf == NULL) {
        spi_dma_fill_pad(len);
        tx_buf = spi_dma_pad;
    }

    if (rx_buf == NULL) {
        rx_buf = spi_dma_pad;
    }

    spi_dma_stop();

    DMA2->stream[SPI1_DMA_RX_STREAM].SM0AR = (uint32_t)rx_buf;
    DMA2->stream[SPI1_DMA_TX_STREAM].SM0AR = (uint32_t)tx_buf;

    DMA2->stream[SPI1_DMA_RX_STREAM].SNDTR = (uint32_t)len;
    DMA2->stream[SPI1_DMA_TX_STREAM].SNDTR = (uint32_t)len;

    SPI1->CR2 |= ((0x1U << SPI_TXDMAEN_POS) | (0x1U << SPI_RXDMAEN_POS));

    DMA2->stream[SPI1_DMA_TX_STREAM].SCR |= (0x1U << EN_POS);
    DMA2->stream[SPI1_DMA_RX_STREAM].SCR |= (0x1U << EN_POS);

    if (!spi_dma_wait_tc(SPI_DMA_TIMEOUT)) {
        spi_dma_stop();
        return SPI_DMA_ERR;
    }

    spi_dma_stop();
    return SPI_DMA_OK;
}

/**
 * Transfers a single byte over SPI1 in polled mode, blocking until complete
 * 
 * @param data    byte to transmit
 * 
 */
uint8_t transfer_SPI (uint8_t data){

    uint8_t rx_data = 0;

    SPI1->DR = data; // Write TX to SPI1 data register
    
    // Keep waiting if SPI is busy OR RX buffer is empty 
    while( ((SPI1->SR)&BIT(7)) || (!((SPI1->SR)&BIT(0))) );

    rx_data = (uint8_t)SPI1->DR; // Read data

    return rx_data;

}


