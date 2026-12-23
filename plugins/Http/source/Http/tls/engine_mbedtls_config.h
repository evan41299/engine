/* The Http plugin's additions to Mbed TLS's default config (MBEDTLS_USER_CONFIG_FILE): the server's
 * threads use it at once, so it locks. Windows has no pthreads: our own mutexes (src/Tls.cpp). */
#pragma once
#define MBEDTLS_THREADING_C
#if defined(_WIN32)
#define MBEDTLS_THREADING_ALT
#else
#define MBEDTLS_THREADING_PTHREAD
#endif
