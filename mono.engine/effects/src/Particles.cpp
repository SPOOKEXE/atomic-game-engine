#include <engine/effects/Particles.hpp>

#include <algorithm>
#include <cmath>

namespace engine::effects {

	namespace {
		// Sixteen bits over a sixty-four metre ceiling, which is a millimetre of
		// resolution. Both halves use the same scale, so a square particle stays
		// square through the round trip.
		constexpr float SIZE_SCALE = 65535.0f / MAX_PARTICLE_SIZE;

		uint32_t PackHalf(float metres) {
			// **Clamped rather than wrapped**, and the low end matters as much as
			// the high: a negative size comes out of a `Squash` past -1, and
			// wrapping it would make an over-squashed particle sixty-four metres
			// across for one frame - a full-screen white flash in the middle of an
			// effect, which reads as a shader fault rather than as a curve.
			const float clamped = std::clamp(metres, 0.0f, MAX_PARTICLE_SIZE);
			return static_cast<uint32_t>(clamped * SIZE_SCALE + 0.5f);
		}
	}

	uint32_t PackParticleSize(float width, float height) {
		return PackHalf(width) | (PackHalf(height) << 16);
	}

	float UnpackParticleWidth(uint32_t packed) {
		return static_cast<float>(packed & 0xFFFFu) / SIZE_SCALE;
	}

	float UnpackParticleHeight(uint32_t packed) {
		return static_cast<float>(packed >> 16) / SIZE_SCALE;
	}

	// `particle-direction.glsl` is the device's copy of this pair.
	uint32_t PackDirection(const core::Vector3 &direction) {
		const float sum = std::abs(direction.X) + std::abs(direction.Y) + std::abs(direction.Z);
		if (!(sum > 0.0f) || std::isinf(sum)) return PackDirection({0.0f, 1.0f, 0.0f});
		float x = direction.X / sum, z = direction.Z / sum;
		if (direction.Y < 0.0f) {
			const float folded = (1.0f - std::abs(z)) * (x < 0.0f ? -1.0f : 1.0f);
			z = (1.0f - std::abs(x)) * (z < 0.0f ? -1.0f : 1.0f);
			x = folded;
		}
		const auto byte = [](float value) {
			return static_cast<uint32_t>(std::clamp(value * 127.0f + 128.5f, 0.0f, 255.0f));
		};
		return byte(x) | (byte(z) << 8);
	}

	core::Vector3 UnpackDirection(uint32_t packed) {
		const float x = (static_cast<float>(packed & 0xFFu) - 128.0f) / 127.0f;
		const float z = (static_cast<float>((packed >> 8) & 0xFFu) - 128.0f) / 127.0f;
		core::Vector3 direction{x, 1.0f - std::abs(x) - std::abs(z), z};
		if (direction.Y < 0.0f) {
			direction.X = (1.0f - std::abs(z)) * (x < 0.0f ? -1.0f : 1.0f);
			direction.Z = (1.0f - std::abs(x)) * (z < 0.0f ? -1.0f : 1.0f);
		}
		return direction.Unit();
	}
}
