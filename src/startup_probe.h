#ifndef LV_STARTUP_PROBE_H
#define LV_STARTUP_PROBE_H
#include <stddef.h>
typedef struct {
    int dir_stat, file_stat, native_open, native_read, stdio_open, header_ok;
    long long size;
    unsigned char native_header[6], stdio_header[6];
    unsigned stdio_read;
} StartupProbe;
/* Read-only probe of one explicit archive root, never enumerates directories. */
void startup_probe(const char *root, StartupProbe *out);
int startup_probe_choose(const StartupProbe *rows, size_t count);
int startup_probe_line(char *out, size_t cap, const char *root, const StartupProbe *row);
#endif
