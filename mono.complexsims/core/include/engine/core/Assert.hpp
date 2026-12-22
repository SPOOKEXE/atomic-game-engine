#pragma once

// Lab shim for the engine's `engine/core/Assert.hpp`, which pulls in the
// engine's logger. Only `ENGINE_ASSERT` is used by the copied solver: checked
// and aborting when NDEBUG is off, compiled out (but still type-checked) when
// it is on, as the engine's `release` build does.

#include <cstdio>
#include <cstdlib>

#ifdef NDEBUG
#define ENGINE_ASSERT(condition) ((void)sizeof(!(condition)))
#else
#define ENGINE_ASSERT(condition)                                                                             \
	((condition) ? (void)0                                                                                   \
				 : (std::fprintf(stderr, "assertion failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__),  \
					std::abort()))
#endif
