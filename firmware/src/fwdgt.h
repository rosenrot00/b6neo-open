#ifndef APP_FWDGT_H
#define APP_FWDGT_H

#include <stdbool.h>

/* Start the free watchdog with IRC40K, prescaler /256 and reload 512. The
 * nominal timeout is 3.3 seconds. The watchdog runs until reset. */
bool fwdgt_start(void);

/* Feed only after the main loop has completed its required safety checks.
 * A stalled loop then allows the independent watchdog to reset the MCU. */
void fwdgt_feed(void);

#endif
