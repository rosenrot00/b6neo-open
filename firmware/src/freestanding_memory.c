#include <stddef.h>

/* GCC lowers zero-initialized structures to memset even with -ffreestanding
 * when the newly linked control modules become live. No C library is linked. */
void *memset(void *destination, int value, size_t length)
{
    volatile unsigned char *bytes = (volatile unsigned char *)destination;
    for (size_t i = 0u; i < length; ++i)
        bytes[i] = (unsigned char)value;
    return destination;
}

void *memcpy(void *restrict destination, const void *restrict source, size_t length)
{
    volatile unsigned char *bytes = destination;
    const unsigned char *input = source;
    for (size_t i = 0u; i < length; ++i)
        bytes[i] = input[i];
    return destination;
}
