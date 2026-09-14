#pragma once
/* common_compat.h — replaces mbed TLS's internal library/common.h (which is NOT
   shipped in the ESP-IDF/arduino SDK) for the vendored ChaCha20/Poly1305/
   ChaChaPoly sources. Provides the config include, the byte macros those files
   use, and force-enables the three modules so their headers declare the API. */
#if !defined(MBEDTLS_CONFIG_FILE)
#include "mbedtls/config.h"
#else
#include MBEDTLS_CONFIG_FILE
#endif
#include <stdint.h>

#ifndef MBEDTLS_CHACHA20_C
#define MBEDTLS_CHACHA20_C
#endif
#ifndef MBEDTLS_POLY1305_C
#define MBEDTLS_POLY1305_C
#endif
#ifndef MBEDTLS_CHACHAPOLY_C
#define MBEDTLS_CHACHAPOLY_C
#endif

#ifndef MBEDTLS_GET_UINT32_LE
#define MBEDTLS_GET_UINT32_LE(data, offset)                     \
    ( ((uint32_t)(data)[(offset)])                              \
    | ((uint32_t)(data)[(offset) + 1] <<  8)                    \
    | ((uint32_t)(data)[(offset) + 2] << 16)                    \
    | ((uint32_t)(data)[(offset) + 3] << 24) )
#endif
#ifndef MBEDTLS_PUT_UINT32_LE
#define MBEDTLS_PUT_UINT32_LE(n, data, offset)                       \
    do {                                                             \
        (data)[(offset)]     = (unsigned char)(((n))       & 0xFF);  \
        (data)[(offset) + 1] = (unsigned char)(((n) >>  8) & 0xFF);  \
        (data)[(offset) + 2] = (unsigned char)(((n) >> 16) & 0xFF);  \
        (data)[(offset) + 3] = (unsigned char)(((n) >> 24) & 0xFF);  \
    } while (0)
#endif
#ifndef MBEDTLS_PUT_UINT64_LE
#define MBEDTLS_PUT_UINT64_LE(n, data, offset)                       \
    do {                                                             \
        (data)[(offset)]     = (unsigned char)(((n))       & 0xFF);  \
        (data)[(offset) + 1] = (unsigned char)(((n) >>  8) & 0xFF);  \
        (data)[(offset) + 2] = (unsigned char)(((n) >> 16) & 0xFF);  \
        (data)[(offset) + 3] = (unsigned char)(((n) >> 24) & 0xFF);  \
        (data)[(offset) + 4] = (unsigned char)(((n) >> 32) & 0xFF);  \
        (data)[(offset) + 5] = (unsigned char)(((n) >> 40) & 0xFF);  \
        (data)[(offset) + 6] = (unsigned char)(((n) >> 48) & 0xFF);  \
        (data)[(offset) + 7] = (unsigned char)(((n) >> 56) & 0xFF);  \
    } while (0)
#endif
