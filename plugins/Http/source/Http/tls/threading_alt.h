/* Mbed TLS's mutex on Windows (MBEDTLS_THREADING_ALT): an SRWLOCK, kept as a pointer-sized value so
 * this header needs no windows.h. src/Tls.cpp installs the functions. */
#pragma once
typedef struct mbedtls_threading_mutex_t {
    void* lock;  /* SRWLOCK */
    char state;  /* nonzero once initialised */
} mbedtls_threading_mutex_t;
