#pragma once

// Eight doubles worked on at once, for the noise and the map of the land of round bodies.
//
// Only for files that `CMakeLists.txt` compiles without fusing products. Then each lane holds the
// bits that the same steps give one double, whatever registers they go through. `Size`, `Root`,
// `Most` and the like are there for one double as well, so a template takes either.
//
// The lanes themselves are in `EightLanes.inl`, because `EightLand.inl` has them once more, in
// registers twice as wide.
//
// @tier L7 · shared

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

#if defined(__SSE2__) || defined(_M_X64)
#define ENGINE_EIGHT_SSE 1
#include <emmintrin.h>
// Whether functions can be made for processors with AVX2 in a file for all of them.
#if defined(__GNUC__) && defined(__x86_64__)
#define ENGINE_EIGHT_TWICE 1
#include <immintrin.h>
#endif
#else
#define ENGINE_EIGHT_SSE 0
#endif

#if !defined(ENGINE_EIGHT_TWICE)
#define ENGINE_EIGHT_TWICE 0
#endif

// A height is some thousand of these steps, and a call for each would cost more than they do.
#if defined(__GNUC__)
#define ENGINE_EIGHT_INLINE [[maybe_unused, gnu::always_inline]] inline
#elif defined(_MSC_VER)
#define ENGINE_EIGHT_INLINE [[maybe_unused, msvc::forceinline]] inline
#else
#define ENGINE_EIGHT_INLINE [[maybe_unused]] inline
#endif

// The pieces that are hundreds of steps each. MSVC makes functions of them: with all of them in
// one, `PlanetGround.cpp` took it an hour and a half.
#if defined(_MSC_VER) && !defined(__clang__)
#define ENGINE_EIGHT_WHOLE [[maybe_unused, msvc::noinline]] inline
#else
#define ENGINE_EIGHT_WHOLE ENGINE_EIGHT_INLINE
#endif

namespace engine::scene::detail {
	namespace {
#define ENGINE_EIGHT_WIDE 0
#include "EightLanes.inl"
#undef ENGINE_EIGHT_WIDE

		// The steps of `EightLanes.inl` for one double.
		//@{
		ENGINE_EIGHT_INLINE bool Any(bool which) {
			return which;
		}
		ENGINE_EIGHT_INLINE bool Both(bool a, bool b) {
			return a && b;
		}
		ENGINE_EIGHT_INLINE double Pick(bool which, double a, double b) {
			return which ? a : b;
		}
		ENGINE_EIGHT_INLINE double Size(double a) {
			return std::abs(a);
		}
		ENGINE_EIGHT_INLINE double Root(double a) {
			return std::sqrt(a);
		}
		ENGINE_EIGHT_INLINE double Most(double a, double b) {
			return a < b ? b : a;
		}
		ENGINE_EIGHT_INLINE double Least(double a, double b) {
			return b < a ? b : a;
		}
		//@}
	}
}
