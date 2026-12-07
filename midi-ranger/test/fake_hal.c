#include "fake_hal.h"

#include <string.h>

#include "hal.h"

uint32_t fake_now;
uint8_t fake_out[FAKE_PORTS][FAKE_OUT_MAX];
int fake_out_len[FAKE_PORTS];
int fake_port_room = -1;
uint8_t fake_caps[FAKE_PORTS];
app_t fake_app;

static uint8_t fake_port_caps(void *ctx, uint8_t port);
static uint32_t fake_now_us(void *ctx);
static bool fake_port_write(void *ctx, uint8_t port, const uint8_t *data, uint8_t len);

hal_t fake_hal = {NULL, fake_port_caps, fake_now_us, fake_port_write};

void fake_reset(void)
{
    fake_now = 0;
    fake_port_room = -1;
    memset(fake_out, 0, sizeof fake_out);
    memset(fake_out_len, 0, sizeof fake_out_len);
    memset(fake_caps, HAL_PORT_CAN_IN | HAL_PORT_CAN_OUT, sizeof fake_caps);
}

static uint8_t fake_port_caps(void *ctx, uint8_t port)
{
    (void)ctx;
    return port < FAKE_PORTS ? fake_caps[port] : 0;
}

static uint32_t fake_now_us(void *ctx)
{
    (void)ctx;
    return fake_now * 1000u;
}

static bool fake_port_write(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    (void)ctx;
    if (port >= FAKE_PORTS) {
        return false;
    }
    if (fake_port_room >= 0 && len > fake_port_room) {
        return false;
    }
    if (fake_out_len[port] + len > FAKE_OUT_MAX) {
        return false;
    }
    memcpy(&fake_out[port][fake_out_len[port]], data, len);
    fake_out_len[port] += len;
    return true;
}
