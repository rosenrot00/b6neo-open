#ifndef UPDATE_MARKER_H
#define UPDATE_MARKER_H

#include <stdbool.h>
#include <stdint.h>

enum { UPDATE_MARKER_PREFIX_SIZE = 18 };

/* Snapshot the marker and model bytes in flash address order. */
void update_marker_read_prefix(uint8_t prefix[UPDATE_MARKER_PREFIX_SIZE]);

/* Accept the erased and app-start markers with a valid model descriptor. */
bool update_marker_has_idle_prefix(void);

/* Set the bootloader's update request while preserving the rest of its flash
 * page. The caller disarms the output and requests reset. */
bool update_marker_prepare(void);

#endif
