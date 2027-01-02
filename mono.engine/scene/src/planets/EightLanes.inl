// The eight doubles of `Eight.hpp`, written once for each width of register. Included inside of a
// namespace: with `ENGINE_EIGHT_WIDE` over zero in one of its own, for processors with AVX2.

#if ENGINE_EIGHT_WIDE
using EightPart = __m256d;
constexpr size_t EIGHT_PARTS = 2;
#elif ENGINE_EIGHT_SSE
using EightPart = __m128d;
constexpr size_t EIGHT_PARTS = 4;
#else
using EightPart = double;
constexpr size_t EIGHT_PARTS = 8;
#endif

// The one step of a register that each of what follows is.
//@{
#if ENGINE_EIGHT_WIDE
#define ENGINE_EIGHT_STEP(name, ...) ENGINE_EIGHT_INLINE EightPart name(__VA_ARGS__)
ENGINE_EIGHT_STEP(PartOf, double value) {
	return _mm256_set1_pd(value);
}
ENGINE_EIGHT_STEP(PartAt, const double *lanes) {
	return _mm256_loadu_pd(lanes);
}
ENGINE_EIGHT_STEP(PartAt, const float *lanes) {
	return _mm256_cvtps_pd(_mm_loadu_ps(lanes));
}
ENGINE_EIGHT_INLINE void PartTo(double *lanes, EightPart a) {
	_mm256_storeu_pd(lanes, a);
}
ENGINE_EIGHT_STEP(PartPlus, EightPart a, EightPart b) {
	return _mm256_add_pd(a, b);
}
ENGINE_EIGHT_STEP(PartLess, EightPart a, EightPart b) {
	return _mm256_sub_pd(a, b);
}
ENGINE_EIGHT_STEP(PartTimes, EightPart a, EightPart b) {
	return _mm256_mul_pd(a, b);
}
ENGINE_EIGHT_STEP(PartOver, EightPart a, EightPart b) {
	return _mm256_div_pd(a, b);
}
ENGINE_EIGHT_STEP(PartUnder, EightPart a, EightPart b) {
	return _mm256_cmp_pd(a, b, _CMP_LT_OQ);
}
ENGINE_EIGHT_STEP(PartBoth, EightPart a, EightPart b) {
	return _mm256_and_pd(a, b);
}
ENGINE_EIGHT_STEP(PartEither, EightPart a, EightPart b) {
	return _mm256_or_pd(a, b);
}
ENGINE_EIGHT_STEP(PartWithout, EightPart a, EightPart b) {
	return _mm256_andnot_pd(b, a);
}
ENGINE_EIGHT_STEP(PartRoot, EightPart a) {
	return _mm256_sqrt_pd(a);
}
ENGINE_EIGHT_STEP(PartMost, EightPart a, EightPart b) {
	return _mm256_max_pd(b, a);
}
ENGINE_EIGHT_STEP(PartLeast, EightPart a, EightPart b) {
	return _mm256_min_pd(b, a);
}
ENGINE_EIGHT_STEP(PartWhole, EightPart a) {
	return _mm256_floor_pd(a);
}
ENGINE_EIGHT_INLINE bool PartAny(EightPart a) {
	return _mm256_movemask_pd(a) != 0;
}
#elif ENGINE_EIGHT_SSE
#define ENGINE_EIGHT_STEP(name, ...) ENGINE_EIGHT_INLINE EightPart name(__VA_ARGS__)
ENGINE_EIGHT_STEP(PartOf, double value) {
	return _mm_set1_pd(value);
}
ENGINE_EIGHT_STEP(PartAt, const double *lanes) {
	return _mm_loadu_pd(lanes);
}
ENGINE_EIGHT_STEP(PartAt, const float *lanes) {
	return _mm_cvtps_pd(_mm_castsi128_ps(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(lanes))));
}
ENGINE_EIGHT_INLINE void PartTo(double *lanes, EightPart a) {
	_mm_storeu_pd(lanes, a);
}
ENGINE_EIGHT_STEP(PartPlus, EightPart a, EightPart b) {
	return _mm_add_pd(a, b);
}
ENGINE_EIGHT_STEP(PartLess, EightPart a, EightPart b) {
	return _mm_sub_pd(a, b);
}
ENGINE_EIGHT_STEP(PartTimes, EightPart a, EightPart b) {
	return _mm_mul_pd(a, b);
}
ENGINE_EIGHT_STEP(PartOver, EightPart a, EightPart b) {
	return _mm_div_pd(a, b);
}
ENGINE_EIGHT_STEP(PartUnder, EightPart a, EightPart b) {
	return _mm_cmplt_pd(a, b);
}
ENGINE_EIGHT_STEP(PartBoth, EightPart a, EightPart b) {
	return _mm_and_pd(a, b);
}
ENGINE_EIGHT_STEP(PartEither, EightPart a, EightPart b) {
	return _mm_or_pd(a, b);
}
ENGINE_EIGHT_STEP(PartWithout, EightPart a, EightPart b) {
	return _mm_andnot_pd(b, a);
}
ENGINE_EIGHT_STEP(PartRoot, EightPart a) {
	return _mm_sqrt_pd(a);
}
// The instructions take their second of two alike.
ENGINE_EIGHT_STEP(PartMost, EightPart a, EightPart b) {
	return _mm_max_pd(b, a);
}
ENGINE_EIGHT_STEP(PartLeast, EightPart a, EightPart b) {
	return _mm_min_pd(b, a);
}
ENGINE_EIGHT_STEP(PartWhole, EightPart a) {
	const __m128d whole = _mm_cvtepi32_pd(_mm_cvttpd_epi32(a));
	return _mm_sub_pd(whole, _mm_and_pd(_mm_cmplt_pd(a, whole), _mm_set1_pd(1.0)));
}
ENGINE_EIGHT_INLINE bool PartAny(EightPart a) {
	return _mm_movemask_pd(a) != 0;
}
#else
#define ENGINE_EIGHT_STEP(name, ...) ENGINE_EIGHT_INLINE EightPart name(__VA_ARGS__)
ENGINE_EIGHT_STEP(PartOf, double value) {
	return value;
}
ENGINE_EIGHT_STEP(PartAt, const double *lanes) {
	return *lanes;
}
ENGINE_EIGHT_STEP(PartAt, const float *lanes) {
	return double(*lanes);
}
ENGINE_EIGHT_INLINE void PartTo(double *lanes, EightPart a) {
	*lanes = a;
}
ENGINE_EIGHT_STEP(PartPlus, EightPart a, EightPart b) {
	return a + b;
}
ENGINE_EIGHT_STEP(PartLess, EightPart a, EightPart b) {
	return a - b;
}
ENGINE_EIGHT_STEP(PartTimes, EightPart a, EightPart b) {
	return a * b;
}
ENGINE_EIGHT_STEP(PartOver, EightPart a, EightPart b) {
	return a / b;
}
// All bits set, or none, as the registers have it.
ENGINE_EIGHT_STEP(PartUnder, EightPart a, EightPart b) {
	return std::bit_cast<double>(a < b ? ~uint64_t(0) : uint64_t(0));
}
ENGINE_EIGHT_STEP(PartBoth, EightPart a, EightPart b) {
	return std::bit_cast<double>(std::bit_cast<uint64_t>(a) & std::bit_cast<uint64_t>(b));
}
ENGINE_EIGHT_STEP(PartEither, EightPart a, EightPart b) {
	return std::bit_cast<double>(std::bit_cast<uint64_t>(a) | std::bit_cast<uint64_t>(b));
}
ENGINE_EIGHT_STEP(PartWithout, EightPart a, EightPart b) {
	return std::bit_cast<double>(std::bit_cast<uint64_t>(a) & ~std::bit_cast<uint64_t>(b));
}
ENGINE_EIGHT_STEP(PartRoot, EightPart a) {
	return std::sqrt(a);
}
ENGINE_EIGHT_STEP(PartMost, EightPart a, EightPart b) {
	return a < b ? b : a;
}
ENGINE_EIGHT_STEP(PartLeast, EightPart a, EightPart b) {
	return b < a ? b : a;
}
ENGINE_EIGHT_STEP(PartWhole, EightPart a) {
	const auto whole = double(int32_t(a));
	return whole - (a < whole ? 1.0 : 0.0);
}
ENGINE_EIGHT_INLINE bool PartAny(EightPart a) {
	return std::bit_cast<uint64_t>(a) != 0;
}
#endif
#undef ENGINE_EIGHT_STEP
//@}

#define ENGINE_EIGHT_EACH(out, ...)                                                                          \
	for (size_t part = 0; part < EIGHT_PARTS; ++part)                                                        \
	(out).V[part] = __VA_ARGS__

struct Eight {
	using Lanes = std::array<double, 8>;
	EightPart V[EIGHT_PARTS];

	Eight() = default;
	// All the same.
	ENGINE_EIGHT_INLINE Eight(double value) {
		ENGINE_EIGHT_EACH(*this, PartOf(value));
	}
	// From registers. One that reads what was only just written to memory waits for it.
	ENGINE_EIGHT_INLINE
	Eight(double a, double b, double c, double d, double e, double f, double g, double h) {
#if ENGINE_EIGHT_WIDE
		V[0] = _mm256_setr_pd(a, b, c, d), V[1] = _mm256_setr_pd(e, f, g, h);
#elif ENGINE_EIGHT_SSE
		V[0] = _mm_setr_pd(a, b), V[1] = _mm_setr_pd(c, d);
		V[2] = _mm_setr_pd(e, f), V[3] = _mm_setr_pd(g, h);
#else
		V[0] = a, V[1] = b, V[2] = c, V[3] = d, V[4] = e, V[5] = f, V[6] = g, V[7] = h;
#endif
	}
	// @param lanes Eight of them.
	//@{
	ENGINE_EIGHT_INLINE explicit Eight(const double *lanes) {
		ENGINE_EIGHT_EACH(*this, PartAt(lanes + part * (8 / EIGHT_PARTS)));
	}
	ENGINE_EIGHT_INLINE explicit Eight(const float *lanes) {
		ENGINE_EIGHT_EACH(*this, PartAt(lanes + part * (8 / EIGHT_PARTS)));
	}
	//@}
	ENGINE_EIGHT_INLINE Lanes Out() const {
		Lanes lanes;
		for (size_t part = 0; part < EIGHT_PARTS; ++part)
			PartTo(lanes.data() + part * (8 / EIGHT_PARTS), V[part]);
		return lanes;
	}
};
#define ENGINE_EIGHT_BY(op, step)                                                                            \
	ENGINE_EIGHT_INLINE Eight operator op(const Eight &a, const Eight &b) {                                  \
		Eight out;                                                                                           \
		ENGINE_EIGHT_EACH(out, step(a.V[part], b.V[part]));                                                  \
		return out;                                                                                          \
	}
ENGINE_EIGHT_BY(+, PartPlus)
ENGINE_EIGHT_BY(-, PartLess)
ENGINE_EIGHT_BY(*, PartTimes)
ENGINE_EIGHT_BY(/, PartOver)
#undef ENGINE_EIGHT_BY
ENGINE_EIGHT_INLINE Eight operator-(const Eight &a) {
	// The sign alone. Zero less it would lose that of a zero.
	return a * -1.0;
}
ENGINE_EIGHT_INLINE Eight &operator+=(Eight &a, const Eight &b) {
	return a = a + b;
}
ENGINE_EIGHT_INLINE Eight &operator*=(Eight &a, const Eight &b) {
	return a = a * b;
}

// Of each lane, whether something holds: all of its bits, or none.
struct EightWhich {
	EightPart V[EIGHT_PARTS];
};
ENGINE_EIGHT_INLINE EightWhich operator<(const Eight &a, const Eight &b) {
	EightWhich out;
	ENGINE_EIGHT_EACH(out, PartUnder(a.V[part], b.V[part]));
	return out;
}
ENGINE_EIGHT_INLINE EightWhich operator>(const Eight &a, const Eight &b) {
	return b < a;
}
ENGINE_EIGHT_INLINE bool Any(const EightWhich &which) {
	EightPart any = which.V[0];
	for (size_t part = 1; part < EIGHT_PARTS; ++part)
		any = PartEither(any, which.V[part]);
	return PartAny(any);
}
ENGINE_EIGHT_INLINE EightWhich Both(const EightWhich &a, const EightWhich &b) {
	EightWhich out;
	ENGINE_EIGHT_EACH(out, PartBoth(a.V[part], b.V[part]));
	return out;
}
ENGINE_EIGHT_INLINE Eight Pick(const EightWhich &which, const Eight &a, const Eight &b) {
	Eight out;
	ENGINE_EIGHT_EACH(
		out, PartEither(PartBoth(a.V[part], which.V[part]), PartWithout(b.V[part], which.V[part]))
	);
	return out;
}
ENGINE_EIGHT_INLINE Eight Size(const Eight &a) {
	Eight out;
	ENGINE_EIGHT_EACH(out, PartWithout(a.V[part], PartOf(-0.0)));
	return out;
}
ENGINE_EIGHT_INLINE Eight Root(const Eight &a) {
	Eight out;
	ENGINE_EIGHT_EACH(out, PartRoot(a.V[part]));
	return out;
}
ENGINE_EIGHT_INLINE Eight Most(const Eight &a, const Eight &b) {
	Eight out;
	ENGINE_EIGHT_EACH(out, PartMost(a.V[part], b.V[part]));
	return out;
}
ENGINE_EIGHT_INLINE Eight Least(const Eight &a, const Eight &b) {
	Eight out;
	ENGINE_EIGHT_EACH(out, PartLeast(a.V[part], b.V[part]));
	return out;
}
// The largest whole number that is not over each. None may be over two milliards.
ENGINE_EIGHT_INLINE Eight Floor(const Eight &a) {
	Eight out;
	ENGINE_EIGHT_EACH(out, PartWhole(a.V[part]));
	return out;
}
#undef ENGINE_EIGHT_EACH

// As those of `GroundNoise.hpp`.
//@{
ENGINE_EIGHT_INLINE Eight Mix(const Eight &from, const Eight &to, const Eight &share) {
	return from + (to - from) * share;
}
ENGINE_EIGHT_INLINE Eight Smooth(const Eight &t) {
	return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}
ENGINE_EIGHT_INLINE Eight Step(double from, double to, const Eight &at) {
	const Eight t = Least(Most((at - from) / (to - from), 0.0), 1.0);
	return t * t * (3.0 - 2.0 * t);
}
//@}
// About the sine of some whole turns, as `Round` of one, for less than two milliards.
ENGINE_EIGHT_INLINE Eight Round(const Eight &turns) {
	const Eight off = turns - Floor(turns + 0.5);
	const Eight arch = off * (8.0 - 16.0 * Size(off));
	return arch * (0.775 + 0.225 * Size(arch));
}
