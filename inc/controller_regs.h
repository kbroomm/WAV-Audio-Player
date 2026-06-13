#ifndef CONTROLLER_REG_H
#define CONTROLLER_REG_H

#include <inttypes.h>
#include <stdint.h>

#define BIT(x) (1UL << (x))



/*
 RCC --> Reset and Clock Control

 from dm00031020 Reference Manual

 Table 34. Register Map
*/
struct rcc {
  volatile uint32_t CR,         // 0x00: Clock control register
                    PLLCFGR,    // 0x04: PLL configuration register
                    CFGR,       // 0x08: Clock configuration register
                    CIR,        // 0x0C: Clock interrupt register
                    AHB1RSTR,   // 0x10: AHB1 peripheral reset register
                    AHB2RSTR,   // 0x14: AHB2 peripheral reset register
                    AHB3RSTR,   // 0x18: AHB3 peripheral reset register
                    RESERVED0,  // 0x1C: Reserved
                    APB1RSTR,   // 0x20: APB1 peripheral reset register
                    APB2RSTR,   // 0x24: APB2 peripheral reset register
                    RESERVED1[2], // 0x28-0x2C: Reserved
                    AHB1ENR,    // 0x30: AHB1 peripheral clock enable register
                    AHB2ENR,    // 0x34: AHB2 peripheral clock enable register
                    AHB3ENR,    // 0x38: AHB3 peripheral clock enable register
                    RESERVED2,  // 0x3C: Reserved
                    APB1ENR,    // 0x40: APB1 peripheral clock enable register
                    APB2ENR,    // 0x44: APB2 peripheral clock enable register
                    RESERVED3[2], // 0x48-0x4C: Reserved
                    AHB1LPENR,  // 0x50: AHB1 peripheral clock enable in low power mode
                    AHB2LPENR,  // 0x54: AHB2 peripheral clock enable in low power mode
                    AHB3LPENR,  // 0x58: AHB3 peripheral clock enable in low power mode
                    RESERVED4,  // 0x5C: Reserved
                    APB1LPENR,  // 0x60: APB1 peripheral clock enable in low power mode
                    APB2LPENR,  // 0x64: APB2 peripheral clock enable in low power mode
                    RESERVED5[2], // 0x68-0x6C: Reserved
                    BDCR,       // 0x70: Backup domain control register
                    CSR,        // 0x74: Clock control & status register
                    RESERVED6[2], // 0x78-0x7C: Reserved
                    SSCGR,      // 0x80: Spread spectrum clock generation register
                    PLLI2SCFGR, // 0x84: PLLI2S configuration register
                    PLLSAICFGR, // 0x88 PLLSAI configuration register
                    DCKCFGR; // 0x8C DCK configuration register
};


struct gpio {
  volatile uint32_t MODER,    // 0x00: Port mode register
                    OTYPER,   // 0x04: Port output type register
                    OSPEEDR,  // 0x08: Port output speed register
                    PUPDR,    // 0x0C: Port pull-up/pull-down register
                    IDR,      // 0x10: Port input data register
                    ODR,      // 0x14: Port output data register
                    BSRR,     // 0x18: Port bit set/reset register
                    LCKR,     // 0x1C: Port configuration lock register
                    AFR[2];   // 0x20-0x24: Alternate function registers (AFR[0]=AFRL, AFR[1]=AFRH)
};


struct systick {
  volatile uint32_t CTRL, LOAD, VAL, CALIB;
};

// accessed via half words --> top 2 bytes of each register is reserved (at least)
struct spi {
    
    volatile uint32_t CR1, // Control Register 1
                      CR2, // Control Register 2
                      SR, // Status Register
                      DR, // Data Register
                      CRCPR, // Cyclic Redundancy Check (CRC) Polynomial Register
                      RXCRCR, //RX CRC Register
                      TXCRCR, //TX CRC Register
                      CFGR, // Configuration Register
                      I2SPR; // Prescaler Register
};

struct i2s {
    
    volatile uint32_t UNUSED1,
                      CR2, // Control Register 2
                      SR, // Status Register
                      DR, // Data Register
                      UNUSED2, 
                      UNUSED3, 
                      UNUSED4, 
                      CFGR, //I2S Configuration Register
                      I2SPR; // Prescaler Register
};

struct usart {
    volatile uint32_t SR, // 0x00: Status register
                      DR, // 0x04: Data register
                      BRR, // 0x08: Baud rate register
                      CR1, // 0x0C: Control register 1
                      CR2, // 0x10: Control register 2
                      CR3, // 0x14: Control register 3
                      GTPR; // 0x18: Guard time and prescaler register
};

struct dma_stream{

  volatile uint32_t SCR, // stream configuration register
                    SNDTR, // stream number of data register
                    SPAR, // stream peripheral address register
                    SM0AR, // stream memory 0 address register
                    SM1AR, // stream memory 1 address register
                    SFCR; // stream FIFO control register
};

struct dma {

    volatile uint32_t LISR, // low interrupt status register
                      HISR,// high interrupt status register
                      LIFCR, // low interrupt flag clear register
                      HIFCR; // high interrupt flag clear register
    struct dma_stream stream[8];                                                                                                    
};


#define RCC ((struct rcc *) 0x40023800)
#define GPIO(bank) ((struct gpio *) (0x40020000 + 0x400 * (bank)))
#define SYSTICK ((struct systick *) 0xe000e010)
#define SPI1 ((struct spi *) 0x40013000)
#define I2S2 ((struct i2s *) 0x40003800)
#define USART2 ((struct usart *) 0x40004400)
#define DMA1 ((struct dma *) 0x40026000)
#define DMA2 ((struct dma *) 0x40026400)


// NVIC registers as per "Cortex M4 Devices Generic User Guide"
#define NVIC_ISER ((volatile uint32_t *) 0xE000E100) // Interupt SET-ENABLE registers
#define NVIC_ICER ((volatile uint32_t *) 0XE000E180) // Interupt CLEAR-ENABLE registers

#define NVIC_ISPR ((volatile uint32_t *) 0XE000E200) // Interupt SET-PENDING registers
#define NVIC_ICPR ((volatile uint32_t *) 0XE000E280) // Interupt CLEAR-PENDING registers

#define NVIC_IABR ((volatile uint32_t *) 0xE000E300) // Interupt active bit registers

#define NVIC_IPR ((volatile uint8_t *) 0xE000E400) // Interupt Priority registers

// divide by 32 (irqn >> 5) to find what ISER, ICER index the IRQ belongs to
static inline void nvic_enable_irq(uint8_t irqn) {
  NVIC_ISER[irqn >> 5] = BIT(irqn & 31U);
}
static inline void nvic_disable_irq(uint8_t irqn) {
  NVIC_ICER[irqn >> 5] = BIT(irqn & 31U);
}
static inline void nvic_set_priority(uint8_t irqn, uint8_t prio) {
  NVIC_IPR[irqn] = (uint8_t) (prio << 4);
}

#endif