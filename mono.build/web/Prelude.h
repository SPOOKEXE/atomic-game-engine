// Included first in every file of a browser build, by mono.build/Toolchain-emscripten.cmake.
//
// Emscripten's <limits.h> defines PAGE_SIZE as a macro, which glibc's does not, so a constant
// of that name stops compiling. The include guard keeps the macro from coming back.
#pragma once

#include <limits.h>

#undef PAGE_SIZE

// Some vendored C++ uses the floating-point std::abs and std::fabs through a header that only
// other standard libraries let in.
#ifdef __cplusplus
#include <cmath>
#endif
