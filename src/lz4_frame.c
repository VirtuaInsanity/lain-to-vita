#include "lz4_frame.h"
#include <string.h>
static int length(const unsigned char *src, size_t n, size_t *ip, size_t *out, size_t cap) {
    if (*out != 15)
        return 1;
    unsigned x;
    do {
        if (*ip >= n)
            return 0;
        x = src[(*ip)++];
        if (x > cap - *out)
            return 0;
        *out += x;
    } while (x == 255);
    return 1;
}
int lz4_frame_decode(const unsigned char *src, size_t n, unsigned char *dst, size_t cap) {
    if (!src || !dst || !n || !cap)
        return 0;
    size_t ip = 0, op = 0;
    while (ip < n) {
        unsigned token = src[ip++];
        size_t lit = token >> 4;
        if (lit > cap - op || !length(src, n, &ip, &lit, cap - op) || lit > n - ip ||
            lit > cap - op)
            return 0;
        memcpy(dst + op, src + ip, lit);
        ip += lit;
        op += lit;
        if (ip == n)
            return op == cap;
        if (n - ip < 2)
            return 0;
        unsigned offset = src[ip] | (unsigned)src[ip + 1] << 8;
        ip += 2;
        if (!offset || offset > op)
            return 0;
        size_t m = token & 15u;
        if (cap - op < 4 || m > cap - op - 4 || !length(src, n, &ip, &m, cap - op - 4))
            return 0;
        m += 4;
        /* Preserve LZ4's forward overlap semantics without a byte loop for
           long runs. Each memcpy source is already initialized and disjoint. */
        if (m >= 16) {
            unsigned char *target = dst + op;
            if (offset == 1)
                memset(target, target[-1], m);
            else if (offset >= m)
                memcpy(target, target - offset, m);
            else {
                size_t copied = offset;
                memcpy(target, target - offset, copied);
                while (copied < m) {
                    size_t chunk = m - copied < copied ? m - copied : copied;
                    memcpy(target + copied, target, chunk);
                    copied += chunk;
                }
            }
        } else
            for (size_t j = 0; j < m; j++)
                dst[op + j] = dst[op + j - offset];
        op += m;
    }
    return 0;
}
