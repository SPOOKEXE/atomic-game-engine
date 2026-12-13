#include "WeatherSample.hpp"

#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

namespace engine::weather::detail {

// At -O0 the intrinsic wrappers measured slower than the scalar reference. Keep that build scalar.
#if (defined(__SSE2__) || defined(__ARM_NEON) || defined(__ARM_NEON__)) &&                                   \
	(!defined(__GNUC__) || defined(__OPTIMIZE__))
	namespace {

#if defined(__SSE2__)
		using Lanes = __m128i;
		Lanes Broadcast(uint32_t value) {
			return _mm_set1_epi32(static_cast<int32_t>(value));
		}
		Lanes Load(const std::array<uint32_t, 4> &values) {
			return _mm_loadu_si128(reinterpret_cast<const __m128i *>(values.data()));
		}
		void Store(Lanes value, std::array<uint32_t, 4> &output) {
			_mm_storeu_si128(reinterpret_cast<__m128i *>(output.data()), value);
		}
		Lanes Add(Lanes first, Lanes second) {
			return _mm_add_epi32(first, second);
		}
		Lanes Subtract(Lanes first, Lanes second) {
			return _mm_sub_epi32(first, second);
		}
		Lanes Xor(Lanes first, Lanes second) {
			return _mm_xor_si128(first, second);
		}
		Lanes And(Lanes first, Lanes second) {
			return _mm_and_si128(first, second);
		}
		Lanes ShiftRight(Lanes value, uint32_t shift) {
			return _mm_srl_epi32(value, _mm_cvtsi32_si128(static_cast<int32_t>(shift)));
		}
		Lanes Multiply(Lanes first, Lanes second) {
			// SSE2 multiplies the even lanes to uint64. Interleave low words from both pairs.
			const Lanes even = _mm_mul_epu32(first, second);
			const Lanes odd = _mm_mul_epu32(_mm_srli_si128(first, 4), _mm_srli_si128(second, 4));
			return _mm_unpacklo_epi32(
				_mm_shuffle_epi32(even, _MM_SHUFFLE(2, 0, 2, 0)),
				_mm_shuffle_epi32(odd, _MM_SHUFFLE(2, 0, 2, 0))
			);
		}
#else
		using Lanes = uint32x4_t;
		Lanes Broadcast(uint32_t value) {
			return vdupq_n_u32(value);
		}
		Lanes Load(const std::array<uint32_t, 4> &values) {
			return vld1q_u32(values.data());
		}
		void Store(Lanes value, std::array<uint32_t, 4> &output) {
			vst1q_u32(output.data(), value);
		}
		Lanes Add(Lanes first, Lanes second) {
			return vaddq_u32(first, second);
		}
		Lanes Subtract(Lanes first, Lanes second) {
			return vsubq_u32(first, second);
		}
		Lanes Xor(Lanes first, Lanes second) {
			return veorq_u32(first, second);
		}
		Lanes And(Lanes first, Lanes second) {
			return vandq_u32(first, second);
		}
		Lanes ShiftRight(Lanes value, uint32_t shift) {
			return vshlq_u32(value, vdupq_n_s32(-static_cast<int32_t>(shift)));
		}
		Lanes Multiply(Lanes first, Lanes second) {
			return vmulq_u32(first, second);
		}
#endif

		Lanes HashLanes(Lanes value) {
			value = Xor(value, ShiftRight(value, 16));
			value = Multiply(value, Broadcast(0x7feb352du));
			value = Xor(value, ShiftRight(value, 15));
			value = Multiply(value, Broadcast(0x846ca68bu));
			return Xor(value, ShiftRight(value, 16));
		}

		Lanes SmoothLanes(Lanes fraction) {
			return ShiftRight(
				Add(Multiply(
						Multiply(fraction, fraction),
						Subtract(Broadcast(768), Multiply(Broadcast(2), fraction))
					),
					Broadcast(32768)),
				16
			);
		}

		Lanes InterpolateLanes(Lanes first, Lanes second, Lanes fraction) {
			return ShiftRight(
				Add(Add(Multiply(first, Subtract(Broadcast(256), fraction)), Multiply(second, fraction)),
					Broadcast(128)),
				8
			);
		}

		struct PackedAxis {
			Lanes Lattice;
			Lanes Fraction;
			Lanes Mask;
		};

		PackedAxis AxisLanes(Lanes positionQ8, uint32_t shift) {
			const Lanes local = And(positionQ8, Broadcast((256u << shift) - 1u));
			return {
				ShiftRight(positionQ8, shift + 8u),
				SmoothLanes(ShiftRight(local, shift)),
				Broadcast(0x00ffffffu >> shift)
			};
		}

		Lanes CornerLanes(uint32_t seed, uint32_t purpose, uint32_t epoch, Lanes x, Lanes y, Lanes z) {
			const Lanes key =
				Xor(Xor(Xor(Broadcast(seed ^ purpose ^ Hash(epoch)), Multiply(x, Broadcast(0x9e3779b9u))),
						Multiply(y, Broadcast(0x85ebca6bu))),
					Multiply(z, Broadcast(0xc2b2ae35u)));
			return ShiftRight(HashLanes(key), 24);
		}

		Lanes NoiseAtLanes(
			uint32_t seed, uint32_t purpose, uint32_t epoch, PackedAxis x, PackedAxis y, PackedAxis z
		) {
			const Lanes nextX = And(Add(x.Lattice, Broadcast(1)), x.Mask);
			struct LaneWord {
				Lanes Value;
			};
			std::array<LaneWord, 4> rows{};
			for (uint32_t index = 0; index < 4; index++) {
				const Lanes yCorner = And(Add(y.Lattice, Broadcast(index & 1u)), y.Mask);
				const Lanes zCorner = And(Add(z.Lattice, Broadcast(index >> 1u)), z.Mask);
				rows[index].Value = InterpolateLanes(
					CornerLanes(seed, purpose, epoch, x.Lattice, yCorner, zCorner),
					CornerLanes(seed, purpose, epoch, nextX, yCorner, zCorner),
					x.Fraction
				);
			}
			return InterpolateLanes(
				InterpolateLanes(rows[0].Value, rows[1].Value, y.Fraction),
				InterpolateLanes(rows[2].Value, rows[3].Value, y.Fraction),
				z.Fraction
			);
		}

		// Material positions in Q8 cells, with the uniform wind and any updraft removed.
		struct PackedPositions {
			Lanes X;
			Lanes Y;
			Lanes Z;
			// Each lane's wind relative to the steering wind, kept scalar for its signed shift.
			std::array<std::array<int32_t, 4>, 2> DriftQ16{};
			bool Drifts = false;
		};

		Lanes DriftLanes(const std::array<int32_t, 4> &driftQ16, int32_t age) {
			std::array<uint32_t, 4> lanes{};
			for (size_t lane = 0; lane < lanes.size(); ++lane)
				lanes[lane] = DriftQ8(driftQ16[lane], age);
			return Load(lanes);
		}

		Lanes NoiseLanes(
			const WeatherDefinition &definition,
			const WeatherTime &time,
			const PackedPositions &positions,
			uint32_t purpose,
			uint32_t shift
		) {
			const LatticeRotation rotation = PurposeRotation(purpose);
			const Lanes cosine = Broadcast(rotation.Cos);
			const Lanes sine = Broadcast(rotation.Sin);
			const uint32_t horizontalShift = shift + rotation.ExtraShift;
			const PackedAxis y = AxisLanes(positions.Y, shift);
			const uint32_t seed = definition.Seed ^ Hash(definition.LayerKey);
			const auto noiseOf = [&](const NoiseEpoch &epoch) {
				Lanes materialX = positions.X;
				Lanes materialZ = positions.Z;
				if (positions.Drifts) {
					materialX = Subtract(materialX, DriftLanes(positions.DriftQ16[0], epoch.Age));
					materialZ = Subtract(materialZ, DriftLanes(positions.DriftQ16[1], epoch.Age));
				}
				return NoiseAtLanes(
					seed,
					purpose,
					epoch.Epoch,
					AxisLanes(Add(Multiply(materialX, cosine), Multiply(materialZ, sine)), horizontalShift),
					y,
					AxisLanes(
						Subtract(Multiply(materialZ, cosine), Multiply(materialX, sine)), horizontalShift
					)
				);
			};
			const auto epochs = NoiseEpochs(time.PhaseTick, purpose);
			const uint32_t phase =
				static_cast<uint32_t>(detail::EvolutionTick(time.PhaseTick, purpose) & 255u);
			return InterpolateLanes(noiseOf(epochs[0]), noiseOf(epochs[1]), SmoothLanes(Broadcast(phase)));
		}
	}
#endif

	size_t EvaluatePackedCells(
		const WeatherDefinition &definition,
		const WeatherTime &time,
		std::span<const CellCoordinate> coordinates,
		std::span<EncodedCell> output
	) {
#if (defined(__SSE2__) || defined(__ARM_NEON) || defined(__ARM_NEON__)) &&                                   \
	(!defined(__GNUC__) || defined(__OPTIMIZE__))
		const size_t packedCount = coordinates.size() - coordinates.size() % 4;
		const uint32_t shift = std::min(definition.FeatureShift, 10u);
		const std::array purposes{
			0x46524f4eu,
			0x4d4f4953u,
			0x424f4459u,
			0x45524f53u,
			0x54454d50u,
			0x57494e44u,
			0x57494e45u,
			0x57494e46u
		};
		for (size_t index = 0; index < packedCount; index += 4) {
			std::array<uint32_t, 4> x{}, y{}, z{};
			std::array<CellBackground, 4> backgrounds;
			std::array<std::array<int32_t, 4>, 2> drift{};
			for (size_t lane = 0; lane < 4; lane++) {
				const CellCoordinate &coordinate = coordinates[index + lane];
				backgrounds[lane] = SampleBackground(definition, time, coordinate);
				const MaterialShift &material = backgrounds[lane].Material;
				x[lane] = static_cast<uint32_t>(coordinate.X) * 256u - time.DisplacementQ8[0];
				y[lane] =
					static_cast<uint32_t>(coordinate.Y) * 256u - time.DisplacementQ8[1] - material.RiseQ8;
				z[lane] = static_cast<uint32_t>(coordinate.Z) * 256u - time.DisplacementQ8[2];
				drift[0][lane] = material.DriftQ16[0];
				drift[1][lane] = material.DriftQ16[1];
			}
			const PackedPositions positions{Load(x), Load(y), Load(z), drift, definition.LevelCount != 0};
			std::array<std::array<uint32_t, 4>, 8> fields{};
			for (size_t field = 0; field < fields.size(); field++) {
				const uint32_t fieldShift = field == 0	 ? std::min(shift + 2u, 12u)
											: field == 3 ? (shift > 2u ? shift - 2u : 0u)
														 : shift;
				Store(NoiseLanes(definition, time, positions, purposes[field], fieldShift), fields[field]);
			}
			for (size_t lane = 0; lane < 4; lane++) {
				std::array<uint32_t, 8> noise{};
				for (size_t field = 0; field < noise.size(); field++)
					noise[field] = fields[field][lane];
				output[index + lane] = FinishWeatherSample(
					definition, time, coordinates[index + lane], noise, backgrounds[lane]
				);
			}
		}
		return packedCount;
#else
		(void)definition;
		(void)time;
		(void)coordinates;
		(void)output;
		return 0;
#endif
	}
}
