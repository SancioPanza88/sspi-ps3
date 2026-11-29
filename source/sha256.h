#ifndef SSPI_SHA256_H
#define SSPI_SHA256_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t state[8];
    uint64_t bits;
    uint8_t buf[64];
    size_t used;
} sspi_sha256_t;

void sspi_sha256_init(sspi_sha256_t *c);
void sspi_sha256_update(sspi_sha256_t *c, const void *data, size_t len);
void sspi_sha256_final(sspi_sha256_t *c, uint8_t out[32]);
void sspi_sha256_hex(const uint8_t digest[32], char out[65]);
/* Hash di un file; cancel può interrompere. Restituisce 0 se ok. */
int sspi_sha256_file(const char *path, char out_hex[65], volatile int *cancel,
                void (*progress)(uint64_t done, uint64_t total, void *ctx), void *ctx);

#endif
