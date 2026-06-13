
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include "gpio.h"
#include "controller_regs.h"
#include "serial_shell.h"
#include "systick.h"
#include "spi.h"
#include "microSD_interface.h"
#include "uart.h"
#include "fat32.h"
#include "file_operations.h"
#include "audio_playback.h"
#include "i2s.h"


__attribute__((naked)) void HardFault_Handler(void) {
    __asm volatile(
        "tst lr, #4\n"
        "ite eq\n"
        "mrseq r0, msp\n"
        "mrsne r0, psp\n"
        "b hardfault_decode\n"
    );
}
void hardfault_decode(uint32_t *stack) {
    uint32_t r0  = stack[0];
    uint32_t r1  = stack[1];
    uint32_t r2  = stack[2];
    uint32_t r3  = stack[3];
    uint32_t r12 = stack[4];
    uint32_t lr  = stack[5];
    uint32_t pc  = stack[6];   
    uint32_t psr = stack[7];

    (void)r0; (void)r1; (void)r2; (void)r3; (void)r12; (void)psr;

    uart_write_string("HF pc=");
    uart_write_hex32(pc);
    uart_write_string(" lr=");
    uart_write_hex32(lr);
    uart_write_string("\r\n");


    volatile uint32_t cfsr = *(volatile uint32_t *)0xE000ED28;
    volatile uint32_t bfar = *(volatile uint32_t *)0xE000ED38;
    volatile uint32_t msp;
    __asm volatile("mrs %0, msp" : "=r"(msp));
    uart_write_string(" CFSR=");
    uart_write_hex32(cfsr);
    uart_write_string(" BFAR=");
    uart_write_hex32(bfar);
    uart_write_string(" MSP=");
    uart_write_hex32(msp);

    for (;;) {}
}


int main(void) {

  
  uint16_t led_Orange = PIN('D', 13);
  uint16_t led_Blue = PIN('D', 15); 
 // uint16_t led_Red = PIN('D', 14); 
 // uint16_t led_Green = PIN('D', 12); 

  
  gpio_set_mode(led_Orange, GPIO_MODE_OUTPUT);
  gpio_set_mode(led_Blue, GPIO_MODE_OUTPUT);  
 // gpio_set_mode(led_Red, GPIO_MODE_OUTPUT);
 // gpio_set_mode(led_Green, GPIO_MODE_OUTPUT);

  uart_init(BAUD_RATE);
  
  init_SPI_Clocks();
  config_Pin_af();
  config_SPI();
  config_spi_dma();
  
  
  //sd_test_basic();
  //read_root_dir_test();


  
  flash_led(led_Orange);

  
  
  flash_led(led_Blue);

  audio_init();

  serial_shell_init();

  for (;;) {
    if (audio_is_playing()) {
        i2s_poll_dma_buf_refill();
    }
    serial_shell_poll();

    
  }
}

// Startup code
__attribute__((naked, noreturn)) void _reset(void) {          //naked=don't generate prologue/epilogue  //noreturn=it will never exit
  // memset .bss to zero, and copy .data section to RAM region
  extern long _sbss, _ebss, _sdata, _edata, _sidata;          //linker symbols declared in the .ld file
  for (long *dst = &_sbss; dst < &_ebss; dst++) *dst = 0;
  for (long *dst = &_sdata, *src = &_sidata; dst < &_edata;) *dst++ = *src++;

  main();             
  for (;;) (void) 0;  // Infinite loop in the case if main() returns
}

extern void _estack(void);  // Defined in link.ld
void HardFault_Handler(void);
void DMA1_Stream4_IRQHandler(void);

// 16 standard and 82 STM32 specific handlers
__attribute__((section(".vectors"))) void (*const tab[16 + 82])(void) = { // defines the interrupt vector table and dumps it into .vectors via the linker script
    [0] = _estack, 
    [1] = _reset, 
    [3] = HardFault_Handler, 
    [15] = SysTick_Handler,
    [VECT_DMA1_STREAM4] = DMA1_Stream4_IRQHandler

};