#ifndef SYSTICK_H
#define SYSTICK_H
#include <inttypes.h>
#include <stdbool.h>

extern volatile uint32_t s_ticks;

void systick_init(uint32_t ticks);
void SysTick_Handler(void);
bool timer_expired(uint32_t *t, uint32_t prd, uint32_t now);


#endif