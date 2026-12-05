#include "text_format.h"

#include <stdarg.h>
#include <stdint.h>

typedef struct {
    char *out;
    size_t capacity;
    size_t length;
} TextWriter;

static void put_char(TextWriter *writer, char value)
{
    if (writer->capacity && writer->length < writer->capacity - 1u)
        writer->out[writer->length] = value;
    ++writer->length;
}

static void put_text(TextWriter *writer, const char *value)
{
    if (!value) value = "";
    while (*value) put_char(writer, *value++);
}

static void put_unsigned(TextWriter *writer, unsigned long value, unsigned width,
                         char pad)
{
    char digits[sizeof(unsigned long) * 3u];
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value);
    while (count < width) {
        put_char(writer, pad);
        --width;
    }
    while (count) put_char(writer, digits[--count]);
}

int format_text(char *out, size_t capacity, const char *format, ...)
{
    TextWriter writer = {out, capacity, 0};
    va_list arguments;
    va_start(arguments, format);
    while (*format) {
        if (*format != '%') {
            put_char(&writer, *format++);
            continue;
        }
        ++format;
        if (*format == '%') { put_char(&writer, '%'); ++format; continue; }
        char pad = ' ';
        unsigned width = 0;
        if (*format == '0') { pad = '0'; ++format; }
        while (*format >= '0' && *format <= '9') {
            width = width * 10u + (unsigned)(*format++ - '0');
            if (width > 100u) width = 100u;
        }
        const int long_argument = *format == 'l';
        if (long_argument) ++format;
        switch (*format) {
        case 's': put_text(&writer, va_arg(arguments, const char *)); break;
        case 'u':
            put_unsigned(&writer, long_argument ? va_arg(arguments, unsigned long)
                                                 : va_arg(arguments, unsigned int),
                         width, pad);
            break;
        case 'd': {
            int value = va_arg(arguments, int);
            if (value < 0) {
                put_char(&writer, '-');
                put_unsigned(&writer, (unsigned long)(-(int64_t)value), width, pad);
            } else put_unsigned(&writer, (unsigned long)value, width, pad);
            break;
        }
        default:
            if (*format) put_char(&writer, '?');
            break;
        }
        if (*format) ++format;
    }
    va_end(arguments);
    if (capacity) out[writer.length < capacity ? writer.length : capacity - 1u] = '\0';
    return (int)writer.length;
}

void zero_memory(void *out, size_t count)
{
    volatile unsigned char *bytes = (volatile unsigned char *)out;
    for (size_t i = 0; i < count; ++i) bytes[i] = 0;
}
