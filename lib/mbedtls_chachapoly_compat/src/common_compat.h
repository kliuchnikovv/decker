#pragma once
/* common_compat.h — replaces mbed TLS's internal library/common.h (which is NOT
   shipped in the ESP-IDF/arduino SDK) for the vendored ChaCha20/Poly1305/
   ChaChaPoly sources. Provides the config include, the byte macros those files
   use, and force-enables the three modules so their headers declare the API. */

/* The vendored mbed TLS 2.28 sources read context members directly
   (ctx->queue, ctx->queue_len, ...). Under arduino-esp32 3.x the SDK ships
   mbed TLS 3.x headers where those members are wrapped in MBEDTLS_PRIVATE(),
   which otherwise name-mangles them. Unlock direct access for these (and only
   these) translation units — this header is included only by the shim. Must
   precede any mbedtls header so private_access.h sees it. */
#ifndef MBEDTLS_ALLOW_PRIVATE_ACCESS
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#endif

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

/* mbed TLS 3.x removed the parameter-validation feature (MBEDTLS_CHECK_PARAMS
   and the MBEDTLS_INTERNAL_VALIDATE* macros that platform_util.h used to
   define). The vendored 2.28 sources still reference them; with the feature
   gone the preprocessor leaves them as undeclared identifiers -> undefined
   references at link. Supply them as no-ops (their disabled-2.28 form). */
#ifndef MBEDTLS_INTERNAL_VALIDATE_RET
#define MBEDTLS_INTERNAL_VALIDATE_RET(cond, ret) do { } while (0)
#endif
#ifndef MBEDTLS_INTERNAL_VALIDATE
#define MBEDTLS_INTERNAL_VALIDATE(cond) do { } while (0)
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
