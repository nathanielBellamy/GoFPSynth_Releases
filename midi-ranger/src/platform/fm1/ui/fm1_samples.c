/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 *
 * fm1_samples.c - FM1 Open's sample bank, switched off (plan/03: "a synth, not a sampler",
 * user 2026-11-16). stage.sh puts it in place of FM1 Open's app/samples.c to free flash for
 * midi-ranger's sound pages: the bank is never read from Flash, never bound to the sampler
 * engine, and the browser workbench's sample upload is refused (transfer.c's commands 12..16
 * get -1; its status says "empty"). The engine still calls init / poll. Sampler tracks stay
 * silent. FM1 Open's sample storage in Flash is left untouched.
 */
#include "instrument.h"

void groove_samples_init(void) {}
void groove_samples_poll(void) {}
unsigned groove_samples_status(void) { return 0; } /* empty */
unsigned groove_samples_size(void) { return 0; }
int groove_samples_begin(unsigned bytes) { (void)bytes; return -1; }
int groove_samples_write(unsigned offset, const uint8_t *data, unsigned bytes)
{
    (void)offset; (void)data; (void)bytes;
    return -1;
}
int groove_samples_finish(void) { return -1; }
void groove_samples_cancel(void) {}
int groove_samples_read(unsigned offset, uint8_t *data, unsigned bytes)
{
    (void)offset; (void)data; (void)bytes;
    return -1;
}
