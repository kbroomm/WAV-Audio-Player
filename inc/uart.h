#ifndef UART_H
#define UART_H

#include <inttypes.h>
#include <stdbool.h>

#define UART_TX_PIN PIN('A', 2)  // USART2 TX on PA2
#define UART_RX_PIN PIN('A', 3)  // USART2 RX on PA3

#define APB1_CLK_FREQ 16000000
#define BAUD_RATE 921600

void uart_init(uint32_t baud);
void uart_write_byte(uint8_t c);
bool uart_rx_available(void);
uint8_t uart_read_byte(void);
uint16_t uart_read_line(char *buf, uint16_t max_len);
void uart_write_string(const char *str);
void uart_write_hex(uint8_t value);
void uart_write_hex32(uint32_t value);
void uart_print_buffer(uint8_t *buffer, uint16_t len);


#endif