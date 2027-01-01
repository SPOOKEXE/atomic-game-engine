#pragma once

// The uniform block of `gpu-particle-field.comp`.

#include "weather/PrecipitationGpu.hpp"
#include "weather/WeatherVortexGpu.hpp"

#include <engine/scene/environment/WeatherVortex.hpp>

#include <glm/vec4.hpp>

#include <array>

namespace engine::render {
	// `GpuParticleFieldUniforms::Samples.y`: what decides where a population's particles go.
	inline constexpr uint32_t PARTICLES_GENERIC = 0;
	inline constexpr uint32_t PARTICLES_WEATHER_SAMPLES = 1;
	inline constexpr uint32_t PARTICLES_WEATHER_MAP = 2;

	// What a population that follows the precipitation map reads: the map's place, the rate it stands
	// for with the scale on local rates and the splash rate, the wind its paths were cleared along,
	// and the first samples of layers 1 and 2 with the authored and sized stone switches.
	struct LocalPrecipitationUniforms {
		PrecipitationMapLayout Map;
		glm::vec4 Rates{}, PathWind{};
		glm::uvec4 Paths{};
	};

	struct GpuParticleFieldUniforms {
		glm::vec4 CentreDelta{}, Rotation{0, 0, 0, 1}, Bounds{};
		// Particles, seed, whether to start over, layers.
		glm::uvec4 Control{};
		// Sample rows, the population kind, and as bits of floats how far the splashes' middle lies from
		// the field's along its first and third axis.
		glm::uvec4 Samples{};
		std::array<glm::vec4, 3> Accelerations{};
		glm::vec4 FieldCentre{}, FieldRotation{0, 0, 0, 1}, FieldVector{}, FieldHalf{}, FieldAxis{};
		// The rain map a weather field's drops land on, and the splash ring.
		std::array<glm::vec4, 3> RainMap{};
		glm::vec4 RainState{}, Splash{};
		LocalPrecipitationUniforms Local;
		// The tornadoes that carry the particles: how many, the scale on their wind and the field's
		// `VortexParticles`.
		glm::vec4 VortexState{};
		std::array<VortexUniform, scene::MAX_WEATHER_VORTICES> Vortices{};
	};
}
