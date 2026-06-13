
#ifndef SPI_H
#define SPI_H

#include <inttypes.h>

#define LOW 0
#define HIGH 1

#define CS_PIN PIN('A', 4)

#define SPI1_DMA_RX_STREAM 0U
#define SPI1_DMA_TX_STREAM 3U

//GPIOA bit positions
#define GPIOA_OSPEEDR_4_POS 8U
#define GPIOA_OSPEEDR_5_POS 10U
#define GPIOA_OSPEEDR_6_POS 12U
#define GPIOA_OSPEEDR_7_POS 14U


// SPI CR2 bit positions
#define SPI_TXDMAEN_POS 1U
#define SPI_RXDMAEN_POS 0U

// RCC AHB1 bit positions
#define DMA2EN_POS 22U

// DMA2 stream clear masks
#define SPI_RX_SCR_CLR_MASK 0x0FEFFFFFU
#define SPI_TX_SCR_CLR_MASK 0x0FEFFFFFU

// DMA2 SCR bit positions
#define CHSEL_POS 25U
#define MBURST_POS 23U
#define PBURST_POS 21U
#define PL_POS 16U
#define PINCOS_POS 15U
#define MSIZE_POS 13U
#define PSIZE_POS 11U
#define MINC_POS 10U
#define PINC_POS 9U
#define CIRC_POS 8U
#define DIR_POS 6U
#define PFCTRL_POS 5U
#define TCIE_POS 4U
#define HTIE_POS 3U
#define TEIE_POS 2U
#define DMEIE_POS 1U
#define EN_POS 0U

// DMA2 LISR/LIFCR bit positions
#define TCIF0_POS 5U
#define CTCIF0_POS 5U
#define TCIF3_POS 27U
#define CTCIF3_POS 27U


#define SPI_DMA_BLOCK_SIZE 512U
#define SPI_DMA_OK 0U
#define SPI_DMA_ERR 1U
#define SPI1_DMA_CHSEL 3U
#define SPI_SPEED_SLOW 7U
#define SPI_SPEED_FAST 1U
#define SPI_DMA_TIMEOUT 0x00100000U

#define DMA2_TCIF0_FLAG() ((DMA2->LISR >> TCIF0_POS) & 1U)
#define DMA2_TCIF3_FLAG() ((DMA2->LISR >> TCIF3_POS) & 1U)

void init_SPI_Clocks (void);
void config_Pin_af (void);
void config_SPI (void);
void config_spi_dma(void);
void spi_set_speed_slow(void);
void spi_set_speed_fast(void);
uint8_t transfer_SPI (uint8_t data);
uint8_t spi_dma_exchange(const uint8_t *tx, uint8_t *rx, uint16_t len);

#endif