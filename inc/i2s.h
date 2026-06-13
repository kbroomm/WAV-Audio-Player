#ifndef I2S_H
#define I2S_H

#include <stdint.h>
#define I2S2_AF 5U
#define I2S2_STREAM 4U

#define NUM_VALID_SR 8U

#define VECT_DMA1_STREAM4 31
#define IRQn_DMA1_STREAM4 15



// I2S ERR codes
#define I2S_SUCCESS 0


#define I2S_TIMEOUT_ERR 1
#define I2S_INVALID_SR_ERR 2
#define I2S_INVALID_DATALEN_ERR 3



// ==== I2S Registers====


// I2S clear masks
#define I2S_PR_SAMPLE_RATE_MASK 0x01FFU
#define CFGR_CLR_MASK 0x0FBFU
#define PR_CLR_MASK 0x03FFU
#define CR2_CLR_MASK 0x00F7U
#define CFGR_DATALEN_MASK 0x0006U

// CFGR bit positions
#define I2SMOD_POS 11
#define I2SCFG_POS 8
#define I2SSTD_POS 4
#define CKPOL_POS 3
#define DATLEN_POS 1
#define CHLEN_POS 0
#define I2SE_POS 10


// I2SPR bit positions
#define MCKOE_POS 9
#define ODD_POS 8
#define I2SDIV_POS 0


// CR2 bit positions
#define TXEIE_POS 7
#define RXNEIE_POS 6
#define ERRIE_POS 5
#define TXDMAEN_POS 1
#define RXDMAEN_POS 0

// =====================




// ==== RCC Registers ====

// PLLI2SCFGR clear mask
#define PLLI2SCFGR_CLR_MASK 0x7F007FC0U
#define RCC_SAMPLE_RATE_MASK 0x70007FC0U


// CR clear mask
#define CR_CLR_MASK 0x04010000U


// PLLCFGR clear mask
#define PLLCFGR_CLR_MASK 0x0040001FU

// RCC CFGR clear mask
#define RCC_CFGR_CLR_MASK 0x00800000U



// AHB1 bit positions
#define DMA1EN_POS 21
#define GPIOBEN_POS 1
#define GPIOCEN_POS 2


// APB1 bit positions
#define I2S2EN_POS 14


// CR bit positions
#define HSEON_POS 16
#define PLLI2S_POS 26
#define HSERDY_POS 17
#define PLLI2SRDY_POS 27

// PLLCFGR bit positions
#define PLLSRC_POS 22
#define PLLM_POS 0

// I2SSRC bit positions
#define I2SSRC_POS 23

// PLLI2SCFGR bit positions
#define PLLI2SR_POS 28
#define PLLI2SQ_POS 24	
#define PLLI2SN_POS 6

// =======================



// ==== DMA1 Registers ====

// SCR[4] CLear mask
#define S4CR_CLR_MASK 0x0FEFFFFFU


// SCR[4] bit positions
#define CHSEL_POS 25U
#define MBURST_POS 23U
#define PBURST_POS 21U
#define CT_POS 19U
#define DBM_POS 18U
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


// HISR bit positions
#define TCIF4_POS 5U
#define HTIF4_POS 4U


// HIFCR bit positions
#define CTCIF4_POS 5U
#define CHTIF4_POS 4U
// ========================



#define DMA1_TCIF4_FLAG() ((DMA1->HISR >> TCIF4_POS) & 1)
#define DMA1_HTIF4_FLAG() ((DMA1->HISR >> HTIF4_POS) & 1)

#define I2S_BUF_SAMPLES 1024U

void i2s_init(void);
uint8_t i2s_set_sample_rate(uint32_t sample_rate);
uint8_t i2s_set_data_format(uint8_t data_len);
void i2s_tx_dma_start(void);
void i2s_tx_dma_stop(void);
uint32_t i2s_get_buffer_bytes(void);
uint32_t i2s_get_idle_buffer(void);
void i2s_clear_dma_buffers(void);
uint32_t *i2s_dma_buffer(uint8_t index);
uint8_t i2s_pcm_to_buf(uint8_t *pcm_buf, uint32_t pcm_bytes, uint32_t *dst_buf,
                       uint8_t bits_per_sample);
void DMA1_Stream4_IRQHandler(void);
void i2s_disable_irq(void);
void i2s_poll_dma_buf_refill (void);
uint32_t i2s_get_underrun_count(void);

#endif