#include <inttypes.h>
#include <stdbool.h>
#include "uart.h"
#include "controller_regs.h"
#include "gpio.h"


void uart_init(uint32_t baud) {
    // Enable USART2 clock (APB1)
    RCC->APB1ENR |= BIT(17);
    
    // Configure PA2 (TX) and PA3 (RX) as alternate function
    gpio_set_mode(UART_TX_PIN, GPIO_MODE_AF);
    gpio_set_mode(UART_RX_PIN, GPIO_MODE_AF);
    gpio_set_af(UART_TX_PIN, 7);  // AF7 = USART2
    gpio_set_af(UART_RX_PIN, 7);  // AF7 = USART2
    
   
    // BRR = APB1_CLK / baud
    USART2->BRR = APB1_CLK_FREQ / baud;
    
    // Enable UART, TX, RX
    USART2->CR1 = BIT(13) | BIT(3) | BIT(2);  // UE | TE | RE
}

void uart_write_byte(uint8_t c) {
    // Wait until TX buffer is empty (TXE bit)
    while (!(USART2->SR & BIT(7))) {}
    USART2->DR = c;
}

bool uart_rx_available(void) {
    // When RXNE is set data is ready to be read
    return (USART2->SR & BIT(5)) != 0U;
}

uint8_t uart_read_byte(void) {
    while (!uart_rx_available()) {}

    // Lower half-word of the DR holds slave data
    return (uint8_t)(USART2->DR & 0xFFU);
}

uint16_t uart_read_line(char *buf, uint16_t max_len) {
    if (!buf || max_len == 0U) {
        return 0U;
    }

    uint16_t i = 0U;
    for (;;) {
        char c = (char)uart_read_byte();
        if (c == '\n') {
            break;
        }
        if (c == '\r') {
            continue;
        }
        if (i + 1U < max_len) {
            buf[i++] = c;
        }
    }
    buf[i] = '\0';
    return i;
}

void uart_write_string(const char *str) {
    while (*str) {
        uart_write_byte(*str++);
    }
}

// Write a byte as 2-digit hex
void uart_write_hex(uint8_t value) {
    const char hex[] = "0123456789ABCDEF";
    uart_write_byte(hex[value >> 4]);
    uart_write_byte(hex[value & 0x0F]);
}

// Write a 32-bit value as 8-digit hex
void uart_write_hex32(uint32_t value) {
    uart_write_string("0x");
    uart_write_hex((uint8_t)(value >> 24) & 0xFF);
    uart_write_hex((uint8_t)(value >> 16) & 0xFF);
    uart_write_hex((uint8_t)(value >> 8) & 0xFF);
    uart_write_hex((uint8_t)value & 0xFF);
}

// Print buffer contents as hex dump
void uart_print_buffer(uint8_t *buffer, uint16_t len) {
    for (uint16_t i = 0; i < len; i++) {
        if (i % 16 == 0) {
            if (i != 0) uart_write_string("\r\n");
            uart_write_hex32(i);
            uart_write_string(": ");
        }
        uart_write_hex(buffer[i]);
        uart_write_byte(' ');
    }
    uart_write_string("\r\n");
}