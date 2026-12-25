#pragma once

// Four floats worked on at once, for the loops a physics step spends most in.
//
// @tier L1 · shared

#include <algorithm>
#include <cmath>
#include <cstdint>

#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace engine::core {

	// Four floats under the operations the solvers need. Each is the one IEEE
	// operation on every target, so a lane holds what the same steps give one
	// link alone.
	struct Four {
#if defined(__SSE2__)
		__m128 V;
		static Four Of(float v) {
			return {_mm_set1_ps(v)};
		}
		static Four Load(const float *v) {
			return {_mm_loadu_ps(v)};
		}
		static Four From(float a, float b, float c, float d) {
			return {_mm_setr_ps(a, b, c, d)};
		}
		void Store(float *v) const {
			_mm_storeu_ps(v, V);
		}
		friend Four operator+(Four a, Four b) {
			return {_mm_add_ps(a.V, b.V)};
		}
		friend Four operator-(Four a, Four b) {
			return {_mm_sub_ps(a.V, b.V)};
		}
		friend Four operator*(Four a, Four b) {
			return {_mm_mul_ps(a.V, b.V)};
		}
		friend Four operator/(Four a, Four b) {
			return {_mm_div_ps(a.V, b.V)};
		}
		static Four Max(Four a, Four b) {
			return {_mm_max_ps(a.V, b.V)};
		}
		static Four Min(Four a, Four b) {
			return {_mm_min_ps(a.V, b.V)};
		}
		// Per lane, `v` where it is below (above) `held` and `held` elsewhere, so a NaN or a
		// zero of the other sign never replaces what is held. That is what `glm::min(held, v)`
		// and `glm::max(held, v)` give; `Min` and `Max` differ there from target to target.
		static Four Lower(Four v, Four held) {
			return {_mm_min_ps(v.V, held.V)};
		}
		static Four Higher(Four v, Four held) {
			return {_mm_max_ps(v.V, held.V)};
		}
		static Four Abs(Four a) {
			return {_mm_andnot_ps(_mm_set1_ps(-0.0f), a.V)};
		}
		static Four Sqrt(Four a) {
			return {_mm_sqrt_ps(a.V)};
		}
		// Per lane, `yes` where a <= b and `no` elsewhere.
		static Four WhereUpTo(Four a, Four b, Four yes, Four no) {
			const __m128 mask = _mm_cmple_ps(a.V, b.V);
			return {_mm_or_ps(_mm_and_ps(mask, yes.V), _mm_andnot_ps(mask, no.V))};
		}
		// Per lane, `yes` where a > b and `no` elsewhere.
		static Four WhereOver(Four a, Four b, Four yes, Four no) {
			const __m128 mask = _mm_cmpgt_ps(a.V, b.V);
			return {_mm_or_ps(_mm_and_ps(mask, yes.V), _mm_andnot_ps(mask, no.V))};
		}
		// A bit per lane, the first lowest, set where a <= b.
		static uint32_t MaskUpTo(Four a, Four b) {
			return uint32_t(_mm_movemask_ps(_mm_cmple_ps(a.V, b.V)));
		}
		// The same, set where a > b.
		static uint32_t MaskOver(Four a, Four b) {
			return uint32_t(_mm_movemask_ps(_mm_cmpgt_ps(a.V, b.V)));
		}
#elif defined(__aarch64__)
		float32x4_t V;
		static Four Of(float v) {
			return {vdupq_n_f32(v)};
		}
		static Four Load(const float *v) {
			return {vld1q_f32(v)};
		}
		static Four From(float a, float b, float c, float d) {
			const float v[4] = {a, b, c, d};
			return Load(v);
		}
		void Store(float *v) const {
			vst1q_f32(v, V);
		}
		friend Four operator+(Four a, Four b) {
			return {vaddq_f32(a.V, b.V)};
		}
		friend Four operator-(Four a, Four b) {
			return {vsubq_f32(a.V, b.V)};
		}
		friend Four operator*(Four a, Four b) {
			return {vmulq_f32(a.V, b.V)};
		}
		friend Four operator/(Four a, Four b) {
			return {vdivq_f32(a.V, b.V)};
		}
		static Four Max(Four a, Four b) {
			return {vmaxq_f32(a.V, b.V)};
		}
		static Four Min(Four a, Four b) {
			return {vminq_f32(a.V, b.V)};
		}
		// Per lane, `v` where it is below (above) `held` and `held` elsewhere, so a NaN or a
		// zero of the other sign never replaces what is held. That is what `glm::min(held, v)`
		// and `glm::max(held, v)` give; `Min` and `Max` differ there from target to target.
		static Four Lower(Four v, Four held) {
			return {vbslq_f32(vcltq_f32(v.V, held.V), v.V, held.V)};
		}
		static Four Higher(Four v, Four held) {
			return {vbslq_f32(vcgtq_f32(v.V, held.V), v.V, held.V)};
		}
		static Four Abs(Four a) {
			return {vabsq_f32(a.V)};
		}
		static Four Sqrt(Four a) {
			return {vsqrtq_f32(a.V)};
		}
		// Per lane, `yes` where a <= b and `no` elsewhere.
		static Four WhereUpTo(Four a, Four b, Four yes, Four no) {
			return {vbslq_f32(vcleq_f32(a.V, b.V), yes.V, no.V)};
		}
		// Per lane, `yes` where a > b and `no` elsewhere.
		static Four WhereOver(Four a, Four b, Four yes, Four no) {
			return {vbslq_f32(vcgtq_f32(a.V, b.V), yes.V, no.V)};
		}
		// A bit per lane, the first lowest, set where a <= b.
		static uint32_t MaskUpTo(Four a, Four b) {
			const uint32_t bits[4] = {1, 2, 4, 8};
			return vaddvq_u32(vandq_u32(vcleq_f32(a.V, b.V), vld1q_u32(bits)));
		}
		// The same, set where a > b.
		static uint32_t MaskOver(Four a, Four b) {
			const uint32_t bits[4] = {1, 2, 4, 8};
			return vaddvq_u32(vandq_u32(vcgtq_f32(a.V, b.V), vld1q_u32(bits)));
		}
#else
		float V[4];
		template <typename Each> static Four Make(Each &&each) {
			return {{each(0), each(1), each(2), each(3)}};
		}
		static Four Of(float v) {
			return {{v, v, v, v}};
		}
		static Four Load(const float *v) {
			return {{v[0], v[1], v[2], v[3]}};
		}
		static Four From(float a, float b, float c, float d) {
			return {{a, b, c, d}};
		}
		void Store(float *v) const {
			for (int k = 0; k < 4; ++k)
				v[k] = V[k];
		}
		friend Four operator+(const Four &a, const Four &b) {
			return Make([&](int k) { return a.V[k] + b.V[k]; });
		}
		friend Four operator-(const Four &a, const Four &b) {
			return Make([&](int k) { return a.V[k] - b.V[k]; });
		}
		friend Four operator*(const Four &a, const Four &b) {
			return Make([&](int k) { return a.V[k] * b.V[k]; });
		}
		friend Four operator/(const Four &a, const Four &b) {
			return Make([&](int k) { return a.V[k] / b.V[k]; });
		}
		static Four Max(const Four &a, const Four &b) {
			return Make([&](int k) { return std::max(a.V[k], b.V[k]); });
		}
		static Four Min(const Four &a, const Four &b) {
			return Make([&](int k) { return std::min(a.V[k], b.V[k]); });
		}
		// Per lane, `v` where it is below (above) `held` and `held` elsewhere, so a NaN or a
		// zero of the other sign never replaces what is held. That is what `glm::min(held, v)`
		// and `glm::max(held, v)` give; `Min` and `Max` differ there from target to target.
		static Four Lower(const Four &v, const Four &held) {
			return Make([&](int k) { return v.V[k] < held.V[k] ? v.V[k] : held.V[k]; });
		}
		static Four Higher(const Four &v, const Four &held) {
			return Make([&](int k) { return v.V[k] > held.V[k] ? v.V[k] : held.V[k]; });
		}
		static Four Abs(const Four &a) {
			return Make([&](int k) { return std::abs(a.V[k]); });
		}
		static Four Sqrt(const Four &a) {
			return Make([&](int k) { return std::sqrt(a.V[k]); });
		}
		// Per lane, `yes` where a <= b and `no` elsewhere.
		static Four WhereUpTo(const Four &a, const Four &b, const Four &yes, const Four &no) {
			return Make([&](int k) { return a.V[k] <= b.V[k] ? yes.V[k] : no.V[k]; });
		}
		// Per lane, `yes` where a > b and `no` elsewhere.
		static Four WhereOver(const Four &a, const Four &b, const Four &yes, const Four &no) {
			return Make([&](int k) { return a.V[k] > b.V[k] ? yes.V[k] : no.V[k]; });
		}
		// A bit per lane, the first lowest, set where a <= b.
		static uint32_t MaskUpTo(const Four &a, const Four &b) {
			uint32_t mask = 0;
			for (int k = 0; k < 4; ++k)
				mask |= a.V[k] <= b.V[k] ? 1u << k : 0u;
			return mask;
		}
		// The same, set where a > b.
		static uint32_t MaskOver(const Four &a, const Four &b) {
			uint32_t mask = 0;
			for (int k = 0; k < 4; ++k)
				mask |= a.V[k] > b.V[k] ? 1u << k : 0u;
			return mask;
		}
#endif

		// Turns four lanes of four values into each lane's own four values.
		static void Transpose(Four &a, Four &b, Four &c, Four &d) {
#if defined(__SSE2__)
			_MM_TRANSPOSE4_PS(a.V, b.V, c.V, d.V);
#else
			float rows[4][4];
			a.Store(rows[0]);
			b.Store(rows[1]);
			c.Store(rows[2]);
			d.Store(rows[3]);
			auto column = [&](int k) { return From(rows[0][k], rows[1][k], rows[2][k], rows[3][k]); };
			a = column(0), b = column(1), c = column(2), d = column(3);
#endif
		}

		// The sum of each value's four lanes, as `(0 + 1) + (2 + 3)`.
		static Four Sums(Four a, Four b, Four c, Four d) {
			Transpose(a, b, c, d);
			return (a + b) + (c + d);
		}
	};
}
