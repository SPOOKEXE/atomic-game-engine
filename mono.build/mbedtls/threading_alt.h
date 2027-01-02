#pragma once

// The lock types mbedTLS keeps. Each holds a `std::mutex` or a
// `std::condition_variable_any` that `net/src/tls/Library.cpp` makes and frees.

typedef struct {
	void *Held;
} mbedtls_platform_mutex_t;

typedef struct {
	void *Held;
} mbedtls_platform_condition_variable_t;
