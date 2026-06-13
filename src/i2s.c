#include "controller_regs.h"
#include "gpio.h"
#include "i2s.h"
#include "audio_playback.h"
#include <stdint.h>
#include <string.h>

static uint32_t i2s_dma_buf_0[I2S_BUF_SAMPLES];
static uint32_t i2s_dma_buf_1[I2S_BUF_SAMPLES];

volatile uint8_t g_refill_pending = 0;
volatile uint32_t g_underrun_count = 0;

/**
 * Polls the RCC control register until the external high speed oscillator reports ready,
 * or a timeout is reached
 * 
 */
uint8_t wait_hse_rdy(void){

	for (uint16_t timeout = 0; timeout < 0xFFFF; timeout++){
		
		if ((RCC->CR >> HSERDY_POS) & 1){
			
			return I2S_SUCCESS;
		}
	}

	return I2S_TIMEOUT_ERR;
}


/**
 * Polls the RCC control register until the I2S PLL reports ready,
 * or a timeout is reached
 * 
 */
uint8_t wait_plli2s_rdy(void){

	for (uint16_t timeout = 0; timeout < 0xFFFF; timeout++){
		
		if ((RCC->CR >> PLLI2SRDY_POS) & 1){
			
			return I2S_SUCCESS;
		}
	}

	return I2S_TIMEOUT_ERR;
}



/**
 * Enables GPIO and I2S2 peripheral clocks, clears RCC PLL registers,
 * and configures PLLI2S for 44.1 kHz audio at a 32 bit data frame
 * 
 */
void init_i2s_clocks(void){

	
	// I2S2 clocks
	RCC->AHB1ENR |= ((0x1U << GPIOCEN_POS) // Enable GPIO C clk
					|(0x1U << GPIOBEN_POS) // Enable GPIO B clk
					);

	RCC->APB1ENR |= (0x1U << I2S2EN_POS // Enable I2S2 clk
					);


	// Clear non-reserved bits
	RCC->PLLI2SCFGR &= ~(PLLI2SCFGR_CLR_MASK);

	RCC->CR &= ~(CR_CLR_MASK);

	RCC->PLLCFGR &= ~(PLLCFGR_CLR_MASK);

	RCC->CFGR &= ~(RCC_CFGR_CLR_MASK);



	// Set values for 44.1 kHz 32 bit data frame
	RCC->PLLI2SCFGR |= ((0x4U << PLLI2SR_POS) // PLLR = 4
					   |(0x2U << PLLI2SQ_POS)// PLLI2SQ = 2
					   |(0x1ADU << PLLI2SN_POS) // PLLI2SN = 429
					   );


	RCC->CR |= ((0x1U << HSEON_POS) // Enable HSE
			   |(0x1U << PLLI2S_POS) // Enable PLL for I2S
			   );

	RCC->PLLCFGR |= ((0x1U << PLLSRC_POS) // Select HSE as PLLI2S
					|(0x08U << PLLM_POS) // PLLM = 8: 8 MHz HSE -> 1 MHz PLL reference
					);

	RCC->CFGR |= ((0x0U << I2SSRC_POS) // Set PLLI2S as I2S clock source
				 );

	wait_hse_rdy();
	wait_plli2s_rdy();

}


/**
 * Configures I2S2 WS, CK, SD, and MCK pins for alternate function mode
 * 
 */
void config_i2s_pins(void){

	// I2S2 pin config
	uint16_t pin_I2S2_WS = PIN('B', 9);
	uint16_t pin_I2S2_CK = PIN('B', 10);
	uint16_t pin_I2S2_SD = PIN('C', 3);
	uint16_t pin_I2S2_MCK = PIN('C', 6);

	gpio_set_mode(pin_I2S2_CK, GPIO_MODE_AF);
	gpio_set_mode(pin_I2S2_SD, GPIO_MODE_AF);
	gpio_set_mode(pin_I2S2_WS, GPIO_MODE_AF);
	gpio_set_mode(pin_I2S2_MCK, GPIO_MODE_AF);

	gpio_set_af(pin_I2S2_CK, (uint8_t)I2S2_AF);
	gpio_set_af(pin_I2S2_SD, (uint8_t)I2S2_AF);
	gpio_set_af(pin_I2S2_WS, (uint8_t)I2S2_AF);
	gpio_set_af(pin_I2S2_MCK,(uint8_t)I2S2_AF);

}


/**
 * Clears and applies I2S2 configuration for master transmit, Phillips standard,
 * and TX DMA enabled at 44.1 kHz
 * 
 */
void config_i2s(void){

	// Apply register masks
	I2S2->CFGR &= ~(CFGR_CLR_MASK);

	I2S2->I2SPR &= ~(PR_CLR_MASK);

	I2S2->CR2 &= ~(CR2_CLR_MASK);


	// Apply configurations
	I2S2->CFGR |= ((0x1U << I2SMOD_POS) // I2S mode
				  |(0x2U << I2SCFG_POS) // Master - transmit
				  |(0x0U << I2SSTD_POS) // Phillips standard
				  |(0x0U << CKPOL_POS) // low steady state clk polarity 
				  |(0x1U << DATLEN_POS) // 24 bit data len -> changed based on file
				  |(0x1U << CHLEN_POS) // 32-bit channel length
				  );


	// Set for 44.1 kHz audio at 32 bits data frame
	I2S2->I2SPR |= ((0x0U << MCKOE_POS) // Master clk enabled
				   |(0x0U << ODD_POS) // ODD = 0
				   |(0x13U << I2SDIV_POS) // I2SDIV = 19
				   ); 


	I2S2->CR2 |= ((0x0U << TXEIE_POS) // TXE interrupt masked
				 |(0x0U << RXNEIE_POS) // RXNE interrupt masked
				 |(0x0U << ERRIE_POS) // Error interrupt masked
				 |(0x1U << TXDMAEN_POS) // TX buffer DMA enabled
				 |(0x0U << RXDMAEN_POS) // RX beffer DMA disabled
				 );

	// Enable I2S2
	// I2S2->CFGR |= BIT(10);
}

/**
 * Enables DMA1 and configures stream 4 for double buffered memory-to-peripheral
 * transfers from the I2S DMA buffers to the I2S2 data register
 * 
 */
void config_i2s_dma(void){


	RCC->AHB1ENR |= ((0x1U << DMA1EN_POS) // Enable the DMA1 clk
					);


	// Clear DMA registers
	DMA1->stream[I2S2_STREAM].SCR &= ~(S4CR_CLR_MASK);



	// Configure DMA registers
	DMA1->stream[I2S2_STREAM].SCR |= ((0x0U << CHSEL_POS) // Select channel 0
							  |(0x0U << MBURST_POS) // Mem burst - Single transfer
							  |(0x0U << PBURST_POS) // Peripherial burst - Single burst
							  |(0x0U << CT_POS) // Set Mem 0 as target for 1st transfer
							  |(0x1U << DBM_POS) // Enable Double Buffer Mode
							  |(0x2U << PL_POS) // Set high priority level
							  |(0x0U << PINCOS_POS) // Link address calculation to PSIZE
							  |(0x2U << MSIZE_POS) // Set memory data size to 32 bits
							  |(0x2U << PSIZE_POS) // Set peripheral data size to 32 bits
							  |(0x1U << MINC_POS) // Enable Memory increment mode
							  |(0x0U << PINC_POS) // Disable Peripheral increment mode
							  |(0x1U << CIRC_POS) // Enable circular mode -- forced by DBM
							  |(0x1U << DIR_POS) // Set data transfer dir: mem-to-peripheral
							  |(0x0U << PFCTRL_POS) // Set DMA as flow controller
							  |(0x1U << TCIE_POS) // Enable Transfer Complete interrupt
							  |(0x0U << HTIE_POS) // Disable Half Transfer interrupt
							  |(0x0U << TEIE_POS) // Disable Transfer error interrupt
							  |(0x0U << DMEIE_POS) // Disable direct mode error interrupt
							  |(0x0U << EN_POS) // Disable DMA Stream
							  );


	// Dual buffer memory addresses
	DMA1->stream[I2S2_STREAM].SM0AR = (uint32_t)i2s_dma_buf_0; 
	DMA1->stream[I2S2_STREAM].SM1AR = (uint32_t)i2s_dma_buf_1;


	// Number of data items
	DMA1->stream[I2S2_STREAM].SNDTR = (uint32_t)(I2S_BUF_SAMPLES);

	// Peripheral memory address
	DMA1->stream[I2S2_STREAM].SPAR = (uint32_t)(&I2S2->DR);

}

/**
 * Enables DMA1 stream 4 used for I2S TX transfers
 * 
 */
void i2s_enable_DMA1_Stream4(void){

	DMA1->stream[I2S2_STREAM].SCR |= (0x1U << EN_POS);
}


/**
 * Disables DMA1 stream 4 used for I2S TX transfers
 * 
 */
void i2s_disable_DMA1_Stream4(void){

	DMA1->stream[I2S2_STREAM].SCR &= ~(0x1U << EN_POS);
}

/**
 * Enables the NVIC interrupt for DMA1 stream 4 transfer complete events
 * 
 */
void i2s_enable_irq(void) {

	nvic_enable_irq(IRQn_DMA1_STREAM4);
}

/**
 * Disables the NVIC interrupt for DMA1 stream 4
 * 
 */
void i2s_disable_irq(void) {
	nvic_disable_irq(IRQn_DMA1_STREAM4);
}

/**
 * Initializes I2S clocks, pins, peripheral, DMA, interrupts, and clears DMA buffers
 * 
 */
void i2s_init(void){

	init_i2s_clocks();
	config_i2s_pins();
	config_i2s();
	config_i2s_dma();
	i2s_enable_irq();
	i2s_clear_dma_buffers();
}

/**
 * Helper function that checks whether the passed sample rate is supported by the I2S driver
 * 
 * @param sample_rate    audio sample rate in Hz
 * 
 */
static uint8_t i2s_check_valid_sample_rate(uint32_t sample_rate){

	uint32_t valid_sample_rates[] = {8000, 16000, 32000, 48000, 96000, 22050, 44100, 192000};

	for (uint8_t i = 0; i < NUM_VALID_SR; i++)
	{
		if(sample_rate == valid_sample_rates[i]) {return I2S_SUCCESS;}
	}

	return I2S_INVALID_SR_ERR;
}

/**
 * Reconfigures PLLI2S and I2S prescaler registers for the requested sample rate
 * using values from the STM32 documentation table
 * 
 * @param sample_rate    audio sample rate in Hz
 * 
 */
uint8_t i2s_set_sample_rate(uint32_t sample_rate){


	if (i2s_check_valid_sample_rate(sample_rate) != I2S_SUCCESS){

		return I2S_INVALID_SR_ERR;
	}

	RCC->PLLI2SCFGR &= ~(RCC_SAMPLE_RATE_MASK);
	I2S2->I2SPR &= ~(I2S_PR_SAMPLE_RATE_MASK);

	// Use sample rate table from documentation
	switch (sample_rate) {

		case 44100:
			
			RCC->PLLI2SCFGR |= ((0x4U << PLLI2SR_POS) // PLLR = 4
							   |(0x1ADU << PLLI2SN_POS) // PLLI2SN = 429
							   );

			I2S2->I2SPR |= ((0x0U << ODD_POS) // ODD = 0
				   		   |(0x13U << I2SDIV_POS) // I2SDIV = 19
				   		   ); 
		break;


		case 8000:

			RCC->PLLI2SCFGR |= ((0x3U << PLLI2SR_POS) // PLLR = 3
							   |(0x0C0U << PLLI2SN_POS) // PLLI2SN = 192
							   );

			I2S2->I2SPR |= ((0x1U << ODD_POS) // ODD = 1
				   		   |(0x3EU << I2SDIV_POS) // I2SDIV = 62
				   		   ); 
		break;

		case 16000:

			RCC->PLLI2SCFGR |= ((0x2U << PLLI2SR_POS) // PLLR = 2
							   |(0x100U << PLLI2SN_POS) // PLLI2SN = 256
							   );

			I2S2->I2SPR |= ((0x1U << ODD_POS) // ODD = 1
				   		   |(0x3EU << I2SDIV_POS) // I2SDIV = 62
				   		   ); 
		break;

		case 32000:

			RCC->PLLI2SCFGR |= ((0x5U << PLLI2SR_POS) // PLLR = 5
							   |(0x100U << PLLI2SN_POS) // PLLI2SN = 256
							   );

			I2S2->I2SPR |= ((0x1U << ODD_POS) // ODD = 1
				   		   |(0xCU << I2SDIV_POS) // I2SDIV = 12
				   		   ); 
		break;

		case 48000:

			RCC->PLLI2SCFGR |= ((0x5U << PLLI2SR_POS) // PLLR = 5
							   |(0x180U << PLLI2SN_POS) // PLLI2SN = 384
							   );

			I2S2->I2SPR |= ((0x1U << ODD_POS) // ODD = 1
				   		   |(0xCU << I2SDIV_POS) // I2SDIV = 12
				   		   ); 
		break;

		case 96000:

			RCC->PLLI2SCFGR |= ((0x3U << PLLI2SR_POS) // PLLR = 3
							   |(0x1A8U << PLLI2SN_POS) // PLLI2SN = 424
							   );

			I2S2->I2SPR |= ((0x1U << ODD_POS) // ODD = 1
				   		   |(0xBU << I2SDIV_POS) // I2SDIV = 11
				   		   ); 
		break;

		case 22050:

			RCC->PLLI2SCFGR |= ((0x2U << PLLI2SR_POS) // PLLR = 2
							   |(0x12EU << PLLI2SN_POS) // PLLI2SN = 302
							   );

			I2S2->I2SPR |= ((0x1U << ODD_POS) // ODD = 1
				   		   |(0x53U << I2SDIV_POS) // I2SDIV = 53
				   		   ); 
		break;

		case 192000:

			RCC->PLLI2SCFGR |= ((0x3U << PLLI2SR_POS) // PLLR = 3
							   |(0x102U << PLLI2SN_POS) // PLLI2SN = 258
							   );

			I2S2->I2SPR |= ((0x1U << ODD_POS) // ODD = 1
				   		   |(0x3U << I2SDIV_POS) // I2SDIV = 3
				   		   ); 
		break;


		default: return I2S_INVALID_SR_ERR; 
	
	}

	return I2S_SUCCESS;
}


/**
 * Sets the I2S data frame length to 16, 24, or 32 bits
 * 
 * @param data_len    number of bits per audio sample (16, 24, or 32)
 * 
 */
uint8_t i2s_set_data_format(uint8_t data_len){


	switch (data_len){

		case 32U:

			I2S2->CFGR &= ~(CFGR_DATALEN_MASK);
			I2S2->CFGR |= (0x2U << DATLEN_POS);
		break;


		case 24U:

			I2S2->CFGR &= ~(CFGR_DATALEN_MASK);
			I2S2->CFGR |= (0x1U << DATLEN_POS);
		break;


		case 16U:

			I2S2->CFGR &= ~(CFGR_DATALEN_MASK);
			I2S2->CFGR |= (0x0U << DATLEN_POS);
		break;


	default: return I2S_INVALID_DATALEN_ERR;
	
	}

	return I2S_SUCCESS;
}


/**
 * Enables I2S2 transmit by setting the I2SE bit in the configuration register
 * 
 */
void i2s_tx_start(void){

	I2S2->CFGR |= (0x1U << I2SE_POS);
}


/**
 * Disables I2S2 transmit by clearing the I2SE bit in the configuration register
 * 
 */
void i2s_tx_stop(void){

	I2S2->CFGR &= ~(0x1U << I2SE_POS);
}



/**
 * Starts I2S DMA stream 4 and enables I2S2 transmit
 * 
 */
void i2s_tx_dma_start(void){

	i2s_enable_DMA1_Stream4();
	i2s_tx_start();
}

/**
 * Stops I2S DMA stream 4 and disables I2S2 transmit
 * 
 */
void i2s_tx_dma_stop(void){

	i2s_disable_DMA1_Stream4();
	i2s_tx_stop();
}

/**
 * DMA1 stream 4 interrupt handler. Clears the transfer complete flag and sets
 * a pending flag so the idle buffer can be refilled from the main loop
 * 
 */
void DMA1_Stream4_IRQHandler(void){

	if(DMA1_TCIF4_FLAG()){

		DMA1->HIFCR |= (0x1U << CTCIF4_POS);
		//audio_refill_idle_buffer();
		
		if(g_refill_pending){
			//g_underrun_count++;
		}
		g_refill_pending = 1;


	} 
	
}

/**
 * Polls the refill pending flag and refills the idle DMA buffer when a transfer completes
 * 
 */
void i2s_poll_dma_buf_refill (void){

	if(g_refill_pending){
		g_refill_pending = 0;
		audio_refill_idle_buffer();
	}
}

/**
 * Returns the number of DMA buffer underruns recorded since init
 * 
 */
uint32_t i2s_get_underrun_count(void){
	return g_underrun_count;
}

/**
 * Returns the size of a single I2S DMA buffer in bytes
 * 
 */
uint32_t i2s_get_buffer_bytes(void){

	return I2S_BUF_SAMPLES * sizeof(uint32_t);
}


/**
 * Returns a pointer to one of the two I2S DMA buffers by index
 * 
 * @param index    buffer index, 0 or 1
 * 
 */
uint32_t *i2s_dma_buffer(uint8_t index){

	if (index == 0U) {
		return i2s_dma_buf_0;
	}
	return i2s_dma_buf_1;
}


/**
 * Returns the memory address of the DMA buffer not currently being transmitted.
 * Uses the CT bit in the DMA stream control register to determine which buffer is active
 * 
 */
uint32_t i2s_get_idle_buffer(void){
	
	if ((DMA1->stream[I2S2_STREAM].SCR >> CT_POS) & 1U){
		// free buffer is memory pos 0
		return DMA1->stream[I2S2_STREAM].SM0AR;
	} else{
		// free buffer is memory pos 1
		return DMA1->stream[I2S2_STREAM].SM1AR;
	}
}


/**
 * Zeroes both I2S DMA buffers
 * 
 */
void i2s_clear_dma_buffers(void){

	memset(i2s_dma_buf_0, 0, sizeof(i2s_dma_buf_0));
	memset(i2s_dma_buf_1, 0, sizeof(i2s_dma_buf_1));

}


/**
 * Left aligns a PCM sample within a 32 bit word for I2S transmission
 * 
 * @param data           pointer to the sample value to align
 * 
 * @param i2s_data_len   number of valid bits in the sample
 * 
 */
void i2s_align_data(uint32_t *data, uint8_t i2s_data_len){
	// Format data to be left aligned
	*data = (*data << (32U - i2s_data_len));
}


/**
 * Converts interleaved 16 bit stereo PCM into 32 bit I2S frame words and writes
 * them to a DMA buffer. Remaining samples in the buffer are zero padded
 * 
 * @param pcm_buf           pointer to the source PCM data
 * 
 * @param pcm_bytes         number of PCM bytes available
 * 
 * @param dst_buf           pointer to the destination I2S DMA buffer
 * 
 * @param bits_per_sample   bits per audio sample in the PCM data
 * 
 */
uint8_t i2s_pcm_to_buf(uint8_t *pcm_buf, uint32_t pcm_bytes, uint32_t *dst_buf,
					   uint8_t bits_per_sample){

	const uint32_t bytes_per_frame = (uint32_t)bits_per_sample / 4U;

	if (bytes_per_frame == 0U) {
		return I2S_INVALID_DATALEN_ERR;
	}

	uint32_t samples_to_fill = pcm_bytes / bytes_per_frame;
	if (samples_to_fill > I2S_BUF_SAMPLES) {
		samples_to_fill = I2S_BUF_SAMPLES;
	}

	for (uint32_t dst_idx = 0; dst_idx < samples_to_fill; dst_idx++) {
	    uint16_t left, right;
	    memcpy(&left,  &pcm_buf[dst_idx * 4 + 0], 2);
	    memcpy(&right, &pcm_buf[dst_idx * 4 + 2], 2);
	    dst_buf[dst_idx] = ((uint32_t)left << 16) | (uint32_t)right;
	}

	if (samples_to_fill < I2S_BUF_SAMPLES) {
		memset(dst_buf + samples_to_fill, 0,
		       (I2S_BUF_SAMPLES - samples_to_fill) * sizeof(uint32_t));
	}

	return I2S_SUCCESS;
}