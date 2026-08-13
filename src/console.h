/*
 * USB CDC console: the only place in the firmware that prints, and the only
 * place that blocks. Drains the event ring and handles single-key commands.
 */

#ifndef DETENT_CONSOLE_H
#define DETENT_CONSOLE_H

void console_init(void);

/* Call as often as possible from the main loop. */
void console_task(void);

#endif /* DETENT_CONSOLE_H */
