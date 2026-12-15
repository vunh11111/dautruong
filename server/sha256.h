#ifndef SHA256_H
#define SHA256_H
#include <stddef.h>
#include <stdint.h>
/* SHA-256 tự cài (FIPS 180-4) để server không phụ thuộc thư viện ngoài. */
void sha256(const uint8_t *data, size_t len, uint8_t out[32]);
#endif
