/*
 * board.h - NUCLEO-H753ZI (board MB1364) pin assignments.
 *
 * Bring-up topology (plan/01_running_on_nucleo_sending_midi.md):
 *
 *   port 0  PD6   USART2 RX (AF7)          IN   KeyStep, via opto
 *   port 1  PD5   USART2 TX (AF7)          OUT  synth A
 *   port 2  PG14  USART6 TX (AF7)          OUT  synth B
 *   VCP     PD8   USART3 TX -> ST-LINK VCP      115200: a copy of everything
 *                                              ports 1-2 send (not a core port)
 *           PD9   USART3 RX <- ST-LINK VCP      port 0 instead of PD6 in the
 *                                              stm32-vcp build (MR_STM32_VCP_IN)
 *
 * Checked against UM2407 Rev 6 (MB1364 = NUCLEO-H753ZI), 2026-11-30:
 *   PD6  = CN9 pin 4  (Zio D52, USART_B_RX)    PD5 = CN9 pin 6 (D53, USART_B_TX)
 *   PG14 = CN10 pin 12 (Arduino D2)            3V3 = CN8 pin 7, GND = CN8 pin 11/13, CN9 pin 12
 *   PD8/PD9 go to the ST-LINK VCP (SB12/SB19 ON by default). None of these is
 *   shared with Ethernet, USB or the LEDs.
 */
#ifndef MR_BOARD_H
#define MR_BOARD_H

#include "stm32h7xx.h"

/* HSE: 8 MHz square wave from the ST-LINK's MCO, fed in bypass mode. */
#define BOARD_HSE_HZ 8000000UL
#define BOARD_HSI_HZ 64000000UL

/* User LEDs. LD1 green = MIDI activity, LD3 red = error. (LD2 yellow is PE1,
 * which is also UART8_TX, so we leave it alone.) */
#define BOARD_LED_GPIO       GPIOB
#define BOARD_LED_GPIO_EN    RCC_AHB4ENR_GPIOBEN
#define BOARD_LED_ACTIVITY   0u  /* PB0,  LD1 green */
#define BOARD_LED_ERROR      14u /* PB14, LD3 red   */

/* UART pins: all AF7. */
#define BOARD_UART_AF        7u
#define BOARD_MIDI_A_GPIO    GPIOD /* USART2 */
#define BOARD_MIDI_A_TX_PIN  5u    /* PD5: port 1, Out 1 */
#define BOARD_MIDI_A_RX_PIN  6u    /* PD6: port 0, DIN IN (not in the stm32-vcp build) */
#define BOARD_MIDI_B_GPIO    GPIOG /* USART6 */
#define BOARD_MIDI_B_TX_PIN  14u   /* PG14: port 2, Out 2 */
#define BOARD_VCP_GPIO       GPIOD /* USART3, wired to the ST-LINK's virtual COM port */
#define BOARD_VCP_TX_PIN     8u    /* PD8 */
#define BOARD_VCP_RX_PIN     9u    /* PD9: port 0 in the stm32-vcp build */

#define BOARD_MIDI_BAUD 31250u
#define BOARD_VCP_BAUD  115200u

static inline void board_led(uint32_t pin, int on)
{
    BOARD_LED_GPIO->BSRR = on ? (1u << pin) : (1u << (pin + 16u));
}

#endif /* MR_BOARD_H */
