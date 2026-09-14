# mbedtls-chachapoly-esp32

Supplies **ChaCha20**, **Poly1305** and **ChaCha20-Poly1305** for **arduino-esp32**.

## Why
arduino-esp32 ships a *precompiled* mbedTLS (2.28.x) built without the ChaCha20 /
Poly1305 / ChaChaPoly modules. The headers are present (so code compiles), but the
objects are missing, so anything calling `mbedtls_chacha20_*`, `mbedtls_poly1305_*`
or `mbedtls_chachapoly_*` fails at **link** time:

```
undefined reference to `mbedtls_chachapoly_encrypt_and_tag'
undefined reference to `mbedtls_chacha20_starts'
undefined reference to `mbedtls_poly1305_update'
```

This bites WireGuard/Tailscale (Noise uses ChaCha20-Poly1305) and other modern crypto.

## What it does
Compiles the upstream **mbed TLS 2.28.7** `chacha20.c`, `poly1305.c`, `chachapoly.c`
against the SDK's own mbedTLS headers. mbed TLS's internal `library/common.h` isn't
shipped in the SDK, so it's replaced by a small `src/common_compat.h` (config include
+ the few byte macros these files use + force-enable of the three modules).

## Use
Add it as a dependency and it links — no code changes:

```ini
lib_deps =
    mbedtls-chachapoly-esp32
```

Pinned to mbedTLS 2.28.7 to match arduino-esp32 3.x (mbedTLS 2.28.x). Check your
`tools/sdk/.../mbedtls/version.h` if you're on a different arduino-esp32.

License: Apache-2.0 (upstream mbed TLS).
