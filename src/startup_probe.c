#include "startup_probe.h"
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#ifdef __vita__
#include <psp2/io/stat.h>
#include <psp2/io/fcntl.h>
#else
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#endif
void startup_probe(const char *root, StartupProbe *out) {
    memset(out, 0, sizeof *out);
    out->dir_stat = out->file_stat = out->native_open = out->native_read = out->stdio_open = -1;
    out->size = -1;
    char path[512];
    int n = snprintf(path, sizeof path, "%s/site.bin", root);
    if (n < 0 || (size_t)n >= sizeof path)
        return;
#ifdef __vita__
    SceIoStat st;
    memset(&st, 0, sizeof st);
    out->dir_stat = sceIoGetstat(root, &st);
    memset(&st, 0, sizeof st);
    out->file_stat = sceIoGetstat(path, &st);
    if (out->file_stat >= 0)
        out->size = (long long)st.st_size;
    SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0)
        out->native_open = fd;
    else {
        out->native_open = 0;
        out->native_read = sceIoRead(fd, out->native_header, 6);
        sceIoClose(fd);
    }
#else
    struct stat st;
    out->dir_stat = stat(root, &st) < 0 ? -errno : 0;
    out->file_stat = stat(path, &st) < 0 ? -errno : 0;
    if (!out->file_stat)
        out->size = (long long)st.st_size;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        out->native_open = -errno;
    else {
        out->native_open = 0;
        out->native_read = (int)read(fd, out->native_header, 6);
        close(fd);
    }
#endif
    FILE *f = fopen(path, "rb");
    if (!f) {
        out->stdio_open = errno ? errno : -1;
        return;
    }
    out->stdio_open = 0;
    out->stdio_read = (unsigned)fread(out->stdio_header, 1, 6, f);
    fclose(f);
    const unsigned char *h = out->stdio_header;
    if (out->stdio_read == 6 && !memcmp(h, "LST", 3) && (h[3] == '1' || h[3] == '2') &&
        h[4] == 0xcc && h[5] == 2)
        out->header_ok = 1;
}
int startup_probe_choose(const StartupProbe *rows, size_t count) {
    for (size_t i = 0; i < count; i++)
        if (rows[i].stdio_open == 0 && rows[i].header_ok)
            return (int)i;
    return -1;
}
int startup_probe_line(char *out, size_t cap, const char *root, const StartupProbe *r) {
    return snprintf(out, cap, "%s D:%08lX F:%08lX N:%08lX R:%d C:%d B:%lld", root,
                    (unsigned long)(uint32_t)r->dir_stat, (unsigned long)(uint32_t)r->file_stat,
                    (unsigned long)(uint32_t)r->native_open, r->native_read, r->stdio_open,
                    r->size);
}
