/*
 * Config -> HID intent. This is where the board's behavior actually happens.
 *
 * actions_task() detects edges on the matrix and the encoders, looks each one
 * up in the active config, and drives the two layers in hid.c. It also runs the
 * macro player, which is the only stateful piece: a macro is a sequence over
 * time, so it advances one step per call, gated on the previous step having
 * reached the host.
 *
 * It reads matrix.c and encoder.c state directly and never touches the event
 * ring -- the ring belongs to the DTR-gated console, and keys must work with no
 * terminal attached. It never prints, for the same reason nothing else in the
 * scan path does.
 */

#ifndef DETENT_ACTIONS_H
#define DETENT_ACTIONS_H

#include <stdbool.h>
#include <stdint.h>

void actions_init(void);

/* Dispatch input edges and advance the macro player by at most one step.
 * Call every main-loop iteration, before hid_task(). */
void actions_task(void);

/* True while a macro is playing (console `s`). */
bool actions_macro_active(void);

/* Macro invocations discarded because the pending queue was full, since boot. */
uint32_t actions_macros_dropped(void);

#endif /* DETENT_ACTIONS_H */
