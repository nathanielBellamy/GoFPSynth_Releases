/*
 * clock.h - System clock and the free-running microsecond timer.
 *
 * SYSCLK = 480 MHz from PLL1 (clock.c has the whole tree). The PLL's reference
 * is the ST-LINK's 8 MHz MCO (HSE bypass), or the internal 64 MHz HSI if that
 * never starts: same speeds, but the HSI is too loose for MIDI's +-1 %.
 */
#ifndef MR_CLOCK_H
#define MR_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

#include "stm32h7xx.h"

/* Power (LDO, VOS0), flash wait states, PLL1, caches, TIM2. Returns false if the
 * HSE never became ready (e.g. the ST-LINK MCO solder bridge is open) and the
 * clocks come from the HSI instead. */
bool clock_init(void);

uint32_t clock_sysclk_hz(void); /* 480 MHz */
uint32_t clock_uart_hz(void);   /* 120 MHz: USART2/3/6 kernel clock (APB1/APB2) */

/* Microseconds since clock_init(), from TIM2 (32-bit). Wraps every ~71.6 min;
 * compare with (uint32_t)(now - then). */
static inline uint32_t clock_us(void)
{
    return TIM2->CNT;
}

#endif /* MR_CLOCK_H */
