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

/* The active binding layer, and the only way to change it -- a mode switch has
 * to release what the outgoing layer was holding, so nothing else may assign to
 * it. `next` may be MODE_CYCLE; out-of-range values are ignored. Called by
 * ACTION_MODE and by the console's `m`. */
void actions_set_mode(uint8_t next);
uint8_t actions_mode(void);

/* The active config was rewritten: drop every latched binding, every sounding
 * note, and any macro in flight, then re-seed the mode from the new config.
 * Called only by config_changed() -- nothing else should have to remember that
 * a running macro points into the config it was started from. */
void actions_config_changed(void);

/* True while a macro is playing (console `s`). */
bool actions_macro_active(void);

/*
 * Nothing is held and no macro is in flight -- the precondition for anything
 * that rewrites the config underneath the board.
 *
 * A flash write stops the world for tens of milliseconds with interrupts
 * disabled: under a held key that strands a HID report mid-flight, and
 * mid-macro it aborts the macro anyway, since config_changed() stops the
 * player. Refusing is clearer than either. It lives here rather than in the
 * console because this file already owns every input it asks about, and because
 * the host protocol needs the same answer without the printing layer attached.
 */
bool actions_input_idle(void);

/* Macro invocations discarded because the pending queue was full, since boot. */
uint32_t actions_macros_dropped(void);

#endif /* DETENT_ACTIONS_H */
