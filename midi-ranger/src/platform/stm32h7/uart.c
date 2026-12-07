/*
 * uart.c - Interrupt-driven USART driver (see uart.h).
 */
#include "uart.h"

#include "board.h"

/* Ring sizes: powers of two. TX: a burst of chords for 16 parts on one port
 * fits; the VCP mirrors both MIDI outs. RX: the VCP brings settings SysEx at
 * 115200 baud (595-byte chunks). */
#define RX_SIZE 1024u
#define TX_SIZE 512u
#define VCP_TX_SIZE 1024u

typedef struct {
    volatile uint8_t *buf;
    uint32_t mask;
    volatile uint32_t head; /* producer only */
    volatile uint32_t tail; /* consumer only */
} ring_t;

typedef struct {
    USART_TypeDef *usart;
    ring_t rx, tx;
} uart_t;

static volatile uint8_t s_rx_a[RX_SIZE], s_rx_b[RX_SIZE], s_rx_vcp[RX_SIZE];
static volatile uint8_t s_tx_a[TX_SIZE], s_tx_b[TX_SIZE], s_tx_vcp[VCP_TX_SIZE];

static uart_t s_uart[UART_COUNT] = {
    [UART_MIDI_A] = {USART2, {s_rx_a, RX_SIZE - 1u, 0, 0}, {s_tx_a, TX_SIZE - 1u, 0, 0}},
    [UART_MIDI_B] = {USART6, {s_rx_b, RX_SIZE - 1u, 0, 0}, {s_tx_b, TX_SIZE - 1u, 0, 0}},
    [UART_VCP] = {USART3, {s_rx_vcp, RX_SIZE - 1u, 0, 0}, {s_tx_vcp, VCP_TX_SIZE - 1u, 0, 0}},
};

volatile uart_stats_t g_uart_stats[UART_COUNT];
static volatile uint32_t s_activity;

/* ---- pins ---------------------------------------------------------------- */

static void pin_af(GPIO_TypeDef *gpio, uint32_t pin, uint32_t af, bool pull_up)
{
    uint32_t s2 = pin * 2u;
    gpio->MODER = (gpio->MODER & ~(3u << s2)) | (2u << s2); /* alternate function */
    gpio->OSPEEDR &= ~(3u << s2);                           /* low speed is plenty */
    gpio->OTYPER &= ~(1u << pin);                           /* push-pull */
    gpio->PUPDR = (gpio->PUPDR & ~(3u << s2)) | ((pull_up ? 1u : 0u) << s2);
    volatile uint32_t *afr = &gpio->AFR[pin >> 3];
    uint32_t s4 = (pin & 7u) * 4u;
    *afr = (*afr & ~(0xFu << s4)) | (af << s4);
}

static void pins_init(uart_id_t id, bool rx)
{
    /* RX pins get a pull-up: an unwired input idles high (= UART idle) instead of
     * floating into framing errors. */
    switch (id) {
    case UART_MIDI_A:
        pin_af(BOARD_MIDI_A_GPIO, BOARD_MIDI_A_TX_PIN, BOARD_UART_AF, false);
        if (rx) pin_af(BOARD_MIDI_A_GPIO, BOARD_MIDI_A_RX_PIN, BOARD_UART_AF, true);
        break;
    case UART_MIDI_B:
        pin_af(BOARD_MIDI_B_GPIO, BOARD_MIDI_B_TX_PIN, BOARD_UART_AF, false);
        break;
    case UART_VCP:
        pin_af(BOARD_VCP_GPIO, BOARD_VCP_TX_PIN, BOARD_UART_AF, false);
        if (rx) pin_af(BOARD_VCP_GPIO, BOARD_VCP_RX_PIN, BOARD_UART_AF, true);
        break;
    default:
        break;
    }
}

/* ---- init ---------------------------------------------------------------- */

void uart_init(uart_id_t id, uint32_t baud, bool rx, uint32_t clk_hz)
{
    uart_t *u = &s_uart[id];
    IRQn_Type irq;

    RCC->AHB4ENR |= RCC_AHB4ENR_GPIODEN | RCC_AHB4ENR_GPIOGEN;
    switch (id) {
    case UART_MIDI_A: RCC->APB1LENR |= RCC_APB1LENR_USART2EN; irq = USART2_IRQn; break;
    case UART_MIDI_B: RCC->APB2ENR |= RCC_APB2ENR_USART6EN; irq = USART6_IRQn; break;
    case UART_VCP:    RCC->APB1LENR |= RCC_APB1LENR_USART3EN; irq = USART3_IRQn; break;
    default: return;
    }
    (void)RCC->APB1LENR; /* let the enables land */
    (void)RCC->APB2ENR;
    pins_init(id, rx);

    /* Kernel clock = PCLK (D2CCIP2R reset value). Oversampling by 16: BRR = clk / baud,
     * rounded. 120 MHz / 31250 = 3840 exactly; 120 MHz / 115200 = 1042 (-0.03 %). */
    USART_TypeDef *x = u->usart;
    x->CR1 = 0;
    x->CR2 = 0;
    x->CR3 = 0;
    x->BRR = (clk_hz + baud / 2u) / baud;
    x->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF;
    x->CR1 = USART_CR1_TE | (rx ? (USART_CR1_RE | USART_CR1_RXNEIE) : 0u) | USART_CR1_UE;

    NVIC_SetPriority(irq, 1);
    NVIC_EnableIRQ(irq);
}

/* ---- main loop side ------------------------------------------------------ */

bool uart_write(uart_id_t id, const uint8_t *data, uint32_t len)
{
    uart_t *u = &s_uart[id];
    ring_t *r = &u->tx;
    uint32_t head = r->head;
    if ((r->mask + 1u) - (head - r->tail) < len) {
        g_uart_stats[id].tx_rejected++;
        return false;
    }
    for (uint32_t i = 0; i < len; i++) {
        r->buf[(head + i) & r->mask] = data[i];
    }
    __DMB();
    r->head = head + len;

    /* The ISR clears TXEIE when the ring runs dry: set it under PRIMASK so the
     * read-modify-write of CR1 can't race with that. */
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    u->usart->CR1 |= USART_CR1_TXEIE;
    __set_PRIMASK(primask);
    return true;
}

bool uart_read(uart_id_t id, uint8_t *byte)
{
    ring_t *r = &s_uart[id].rx;
    uint32_t tail = r->tail;
    if (tail == r->head) {
        return false;
    }
    *byte = r->buf[tail & r->mask];
    __DMB();
    r->tail = tail + 1u;
    return true;
}

uint32_t uart_activity(void)
{
    return s_activity;
}

bool uart_any_error(void)
{
    for (unsigned i = 0; i < UART_COUNT; i++) {
        volatile uart_stats_t *s = &g_uart_stats[i];
        if (s->rx_overrun || s->rx_framing || s->rx_noise || s->rx_dropped) {
            return true;
        }
    }
    return false;
}

/* ---- interrupt side ------------------------------------------------------ */

static void uart_irq(uart_id_t id)
{
    uart_t *u = &s_uart[id];
    USART_TypeDef *x = u->usart;
    volatile uart_stats_t *st = &g_uart_stats[id];
    uint32_t isr = x->ISR;

    /* Errors first: ORE keeps the interrupt asserted until it's cleared. */
    if (isr & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE)) {
        if (isr & USART_ISR_ORE) st->rx_overrun++;
        if (isr & USART_ISR_FE) st->rx_framing++;
        if (isr & USART_ISR_NE) st->rx_noise++;
        x->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF;
    }

    if (isr & USART_ISR_RXNE_RXFNE) {
        uint8_t b = (uint8_t)x->RDR; /* reading clears RXNE */
        ring_t *r = &u->rx;
        uint32_t head = r->head;
        if (head - r->tail <= r->mask) {
            r->buf[head & r->mask] = b;
            __DMB();
            r->head = head + 1u;
            st->rx_bytes++;
            s_activity++;
        } else {
            st->rx_dropped++;
        }
    }

    if ((x->CR1 & USART_CR1_TXEIE) && (isr & USART_ISR_TXE_TXFNF)) {
        ring_t *r = &u->tx;
        uint32_t tail = r->tail;
        if (tail != r->head) {
            x->TDR = r->buf[tail & r->mask];
            __DMB();
            r->tail = tail + 1u;
            st->tx_bytes++;
            s_activity++;
        } else {
            x->CR1 &= ~USART_CR1_TXEIE; /* nothing left: stop asking */
        }
    }
}

void USART2_IRQHandler(void) { uart_irq(UART_MIDI_A); }
void USART6_IRQHandler(void) { uart_irq(UART_MIDI_B); }
void USART3_IRQHandler(void) { uart_irq(UART_VCP); }
