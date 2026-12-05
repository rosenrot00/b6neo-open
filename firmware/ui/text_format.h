#ifndef FORMAT_H
#define FORMAT_H

#include <stddef.h>

/* Small, bounded formatter for the UI's integer and text formats. */
int format_text(char *out, size_t capacity, const char *format, ...);
void zero_memory(void *out, size_t count);

#endif
