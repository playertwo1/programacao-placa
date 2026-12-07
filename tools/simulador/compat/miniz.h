// Simulador: o firmware descomprime os quadros do Clawd com o tinfl da ROM do ESP32-S3. Aqui o mesmo
// subconjunto da API é feito com o zlib (deflate cru, saída de tamanho fixo).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <zlib.h>

#define TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF 4

typedef enum { TINFL_STATUS_FAILED = -1, TINFL_STATUS_DONE = 0 } tinfl_status;
typedef struct { int nada; } tinfl_decompressor;

static inline void tinfl_init(tinfl_decompressor *d) { (void)d; }

static inline tinfl_status tinfl_decompress(tinfl_decompressor *d, const uint8_t *in, size_t *n_in, uint8_t *base,
                                            uint8_t *out, size_t *n_out, int flags)
{
    (void)d; (void)base; (void)flags;
    z_stream z = {0};
    if (inflateInit2(&z, -15) != Z_OK) return TINFL_STATUS_FAILED;
    z.next_in = (Bytef *)in;
    z.avail_in = (uInt)*n_in;
    z.next_out = out;
    z.avail_out = (uInt)*n_out;
    int r = inflate(&z, Z_FINISH);
    *n_in = z.total_in;
    *n_out = z.total_out;
    inflateEnd(&z);
    return r == Z_STREAM_END ? TINFL_STATUS_DONE : TINFL_STATUS_FAILED;
}
