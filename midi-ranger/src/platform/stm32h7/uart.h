/*
 * uart.h - Interrupt-driven USART driver (NUCLEO-H753ZI): one RX ring and one
 * TX ring per UART, a byte per interrupt (RXNE / TXE). No DMA, so the rings
 * can live in DTCM.
 *
 * Main loop = TX producer and RX consumer; the UART's interrupt = the other end.
 */
#ifndef MR_UART_H
#define MR_UART_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    UART_MIDI_A = 0, /* USART2: TX PD5 = port 1 (Out 1), RX PD6 = port 0 (DIN IN) */
    UART_MIDI_B,     /* USART6: TX PG14 = port 2 (Out 2)                          */
    UART_VCP,        /* USART3: PD8 / PD9 = the ST-LINK virtual COM port           */
    UART_COUNT
} uart_id_t;

/* Per-UART counters, readable from gdb (`p g_uart_stats`). */
typedef struct {
    uint32_t rx_bytes;
    uint32_t tx_bytes;
    uint32_t rx_overrun;   /* ORE: a byte arrived before the last one was read */
    uint32_t rx_framing;   /* FE: wrong baud rate, or a floating / miswired RX */
    uint32_t rx_noise;     /* NE */
    uint32_t rx_dropped;   /* the RX ring was full: the main loop fell behind */
    uint32_t tx_rejected;  /* uart_write refused a message (TX ring full) */
} uart_stats_t;

extern volatile uart_stats_t g_uart_stats[UART_COUNT];

/* Pins, clocks, baud rate, interrupts. `rx`: also receive. clk_hz is the
 * USART kernel clock (clock_uart_hz()). */
void uart_init(uart_id_t id, uint32_t baud, bool rx, uint32_t clk_hz);

/* Queue a whole message, or nothing if it doesn't fit (hal.h's contract). */
bool uart_write(uart_id_t id, const uint8_t *data, uint32_t len);

/* One received byte; false if none waiting. */
bool uart_read(uart_id_t id, uint8_t *byte);

/* +1 for every byte moved in either direction on any UART (the activity LED). */
uint32_t uart_activity(void);

/* Any RX error (overrun, framing, noise, RX ring full) since start. */
bool uart_any_error(void);

#endif /* MR_UART_H */
