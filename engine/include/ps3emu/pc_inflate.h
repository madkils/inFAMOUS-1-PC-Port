/* pc_inflate.h -- unpacks one deflate stream whose unpacked size is known (libs/codec/pc_inflate.c). */
#ifndef PC_INFLATE_H
#define PC_INFLATE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* in: raw deflate data (RFC 1951). 1 = it unpacked to exactly n_out bytes. Never reads outside in[0, n_in) nor writes outside
 * out[0, n_out), whatever the data is. Any thread; no memory is asked for (about 12 KB of stack). */
int pc_inflate(const uint8_t* in, size_t n_in, uint8_t* out, size_t n_out);

/* The same behind a zlib header (RFC 1950). The checksum at the end is compared only if check is not 0. */
int pc_inflate_zlib(const uint8_t* in, size_t n_in, uint8_t* out, size_t n_out, int check);

#ifdef __cplusplus
}
#endif
#endif
