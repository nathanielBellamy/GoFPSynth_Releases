/* fake_hal.h - Host stand-in for the hardware: controllable clock, captured output. */
#ifndef MR_FAKE_HAL_H
#define MR_FAKE_HAL_H

#include <stdint.h>

#include "app.h"

#define FAKE_PORTS   6 /* port 0 IN + 5 OUT by default */
#define FAKE_OUT_MAX 4096

extern uint32_t fake_now; /* milliseconds; the HAL reports fake_now * 1000 µs */
extern uint8_t fake_out[FAKE_PORTS][FAKE_OUT_MAX];
extern int fake_out_len[FAKE_PORTS];
extern int fake_port_room;            /* max bytes per write (-1 = unlimited)       */
extern uint8_t fake_caps[FAKE_PORTS]; /* HAL_PORT_CAN_* per port; reset to IN|OUT  */

extern hal_t fake_hal; /* callbacks backed by the fake_* globals above */
extern app_t fake_app; /* the instance most tests drive                */

void fake_reset(void);

#endif
