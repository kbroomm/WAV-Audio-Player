#ifndef GPIO_H
#define GPIO_H

#include <inttypes.h>
#include <stdbool.h>


#define PIN(bank, num) ((((bank) - 'A') << 8) | (num))
#define PINNO(pin) (pin & 255)
#define PINBANK(pin) (pin >> 8)

// Enum values are per datasheet: 0, 1, 2, 3
enum { GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, GPIO_MODE_AF, GPIO_MODE_ANALOG };

void gpio_write(uint16_t pin, bool val);
void gpio_set_mode(uint16_t pin, uint8_t mode);
void gpio_set_af(uint16_t pin, uint8_t af_num);

#endif