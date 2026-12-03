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

#endif /* FETCH_MBEDTLS_CONFIG_H */
