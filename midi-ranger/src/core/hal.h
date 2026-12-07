/*
 * hal.h - The (deliberately tiny) contract between portable core code and
 * a platform: the STM32 board, a plugin host, or the host test fakes.
 *
 * It's a struct of callbacks rather than link-time functions so several
 * independent app instances can live in one process (plugins: one per
 * instance) and each can talk to its own "hardware". `ctx` is passed back to
 * every callback untouched.
 */
#ifndef MR_HAL_H
#define MR_HAL_H

#include <stdbool.h>
#include <stdint.h>

/* What a physical port can do. The board decides (wiring, UARTs available);
 * the app config decides what each port actually is. */
#define HAL_PORT_CAN_IN  0x01u
#define HAL_PORT_CAN_OUT 0x02u

typedef struct {
    void *ctx;

    /* HAL_PORT_CAN_* for a port; 0 if the port doesn't exist. */
    uint8_t (*port_caps)(void *ctx, uint8_t port);

    /* Microseconds since start (R2). Wraps every ~71.6 min; always compare
     * with (uint32_t)(now - then) arithmetic. */
    uint32_t (*now_us)(void *ctx);

    /*
     * Queue bytes for transmission on an output port. All-or-nothing: returns
     * false (and queues nothing) if the port doesn't exist or lacks room, so
     * messages are never torn in half.
     */
    bool (*port_write)(void *ctx, uint8_t port, const uint8_t *data, uint8_t len);
} hal_t;

#endif /* MR_HAL_H */
