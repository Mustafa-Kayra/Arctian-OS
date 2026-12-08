/*
 * Userland musl mbedTLS override for Arctian fetch CLI.
 * Undoes kernel bare-metal overrides at the end of mbedtls_config.h.
 */
#ifndef FETCH_MBEDTLS_CONFIG_H
#define FETCH_MBEDTLS_CONFIG_H

#define MBEDTLS_FS_IO
#define MBEDTLS_NET_C
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE

#undef MBEDTLS_NO_PLATFORM_ENTROPY
#undef MBEDTLS_ENTROPY_HARDWARE_ALT
#undef MBEDTLS_PLATFORM_MEMORY
#undef MBEDTLS_MEMORY_BUFFER_ALLOC_C

/* Fast AEAD ciphers & TLS 1.3/1.2 key exchanges */
#ifndef MBEDTLS_CHACHA20_C
#define MBEDTLS_CHACHA20_C
#endif
#ifndef MBEDTLS_POLY1305_C
#define MBEDTLS_POLY1305_C
#endif
#ifndef MBEDTLS_CHACHAPOLY_C
#define MBEDTLS_CHACHAPOLY_C
#endif
#ifndef MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#endif
#ifndef MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#endif
#ifndef MBEDTLS_SSL_PROTO_TLS1_3
#define MBEDTLS_SSL_PROTO_TLS1_3
#endif
/* Runtime-CPUID-checked x86-64 AES-NI (safe on non-AES-NI / QEMU TCG CPUs) */
#ifndef MBEDTLS_AESNI_C
#define MBEDTLS_AESNI_C
#endif

/* Max TLS record payload (16 KiB) to minimize record & syscall overhead */
#undef MBEDTLS_SSL_IN_CONTENT_LEN
#define MBEDTLS_SSL_IN_CONTENT_LEN  16384
#undef MBEDTLS_SSL_OUT_CONTENT_LEN
#define MBEDTLS_SSL_OUT_CONTENT_LEN 16384

#endif /* FETCH_MBEDTLS_CONFIG_H */
