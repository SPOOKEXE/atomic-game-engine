#pragma once

// The clouds round a planet: a shell of weather that follows its climate, from the ground to space.
//
// `planet-cloud-cover.comp` paints the weather of the whole planet as a cube picture, in a frame that the
// wind carries round it. `planet-cloud-field.glsl` breaks that up into clouds with noise fixed to the same
// frame. What is drawn (`planet-clouds.comp`) and what shades the ground (`planet-cloud-shadow.comp`) both
// read it. All follows from the planet, its clouds and the time, so every client has the same weather.
//
// @tier L12 · client

#include "AirModel.hpp"
#include "SceneDepth.hpp"
#include "weather/WeatherShadows.hpp"

#include <engine/parallel/Tasks.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace engine::render {
	// `PlanetCloudShell` in `planet-cloud-rows.glsl`, which names the parts.
	struct PlanetCloudRows {
		std::array<glm::vec4, 3> Turn{};
		std::array<glm::vec4, 4> Cells{};
		glm::vec4 Heights{}, Look{}, Colour{}, Levels{};
	};
	static_assert(sizeof(PlanetCloudRows) == 176);

	inline constexpr size_t PLANET_STORMS = 28;
	// Texels along a side of the picture of the weather, and seconds from one to the next.
	inline constexpr uint32_t PLANET_CLOUD_SIDE = 512;
	inline constexpr double PLANET_CLOUD_STEP = 8.0;

	// `Pass` in `planet-cloud-cover.comp`.
	struct PlanetCloudCoverRows {
		std::array<glm::vec4, 3> Back{};
		glm::vec4 Change{}, Look{};
		std::array<glm::vec4, PLANET_STORMS> StormAt{}, StormLook{};
	};

	// The rows of `PlaceRows` go before it, in a block of their own.
	struct PlanetCloudShadowRows {
		PlanetCloudRows Shell;
		std::array<glm::vec4, WEATHER_SHADOW_CASCADES> Rings{};
		glm::vec4 ToSun{};
		glm::uvec4 Quality{};
	};
	struct PlanetCloudMarchRows {
		PassUnclip ClipToEye;
		PlanetCloudRows Shell;
		WeatherShadowLightingUniforms Sun;
		glm::vec4 Ambient{}, Sky{};
		glm::uvec4 Extents{}, Quality{};
	};

	// The body whose clouds an eye sees, or null: the nearest, where it has air and the world has clouds.
	const scene::PlanetSet::Body *
	CloudedPlanet(const scene::Environment &environment, const core::Vector3 &eye);
	// Whether those clouds shade the ground.
	bool PlanetCloudCastsShadow(const scene::Environment &environment);

	// The shell for an eye at a moment of `Environment::CloudTime`.
	PlanetCloudRows PlanetCloudRowsOf(
		const scene::Environment &environment,
		const scene::PlanetSet::Body &body,
		const core::Vector3 &eye,
		double time
	);
	// Metres that the clouds over a place moved in a time, relative to the ground.
	glm::dvec3 PlanetCloudTravel(
		const scene::Environment &environment,
		const scene::PlanetSet::Body &body,
		const core::Vector3 &eye,
		double from,
		double to
	);
	// The picture of the weather at a moment. The face is left to the caller.
	PlanetCloudCoverRows PlanetCloudCoverRowsOf(
		const scene::Environment &environment, const scene::PlanetSet::Body &body, double time
	);

	// The two axes of that map across the sunlight, as in `planet-cloud-sun.glsl`.
	void PlanetSunAxes(const glm::vec3 &toSun, glm::dvec3 &right, glm::dvec3 &over);

	struct PlanetCloudShadowPlan {
		WeatherShadowPlan Map;
		PlanetCloudShadowRows Rows;
	};
	// The map of what the clouds take of the sun, round the ground under `focus`.
	//
	// @param held  The way to the sun of the map there is, or zero. It stays until the sun is another one.
	// @param cover Which picture of the weather it is made from.
	PlanetCloudShadowPlan PlanPlanetCloudShadow(
		const scene::Environment &environment,
		const scene::PlanetSet::Body &body,
		const core::Vector3 &focus,
		const core::Vector3 &eye,
		core::Vector3 toSun,
		core::Vector3 held,
		uint64_t cover
	);

	// The pictures and programs, for all worlds.
	class PlanetClouds {
	  public:
		// Makes a program: its name, samplers, written images and uniform blocks.
		using Loader = std::function<SDL_GPUComputePipeline *(const char *, uint32_t, uint32_t, uint32_t)>;
		struct Bound {
			SDL_GPUTexture *Cover = nullptr, *Noise = nullptr;
			// Of the weather that is in `Cover`. Zero while there is none.
			uint64_t Signature = 0;
			bool IsValid() const {
				return Cover != nullptr && Noise != nullptr && Signature != 0;
			}
		};

		// The weather of a body, painted as far as it has to be. Between passes, once a frame or more.
		//
		// @param land What the climate is taken from, or null for one that is alike everywhere.
		Bound
		Get(SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			const scene::Environment &environment,
			const scene::PlanetSet::Body &body,
			std::shared_ptr<const scene::PlanetGround> land,
			uint64_t frame,
			const Loader &load);
		bool RecordShadow(
			SDL_GPUCommandBuffer *command,
			const Bound &bound,
			const PlaceRows &place,
			const PlanetCloudShadowPlan &plan,
			SDL_GPUTexture *destination
		) const;
		bool RecordMarch(
			SDL_GPUCommandBuffer *command,
			const Bound &bound,
			const PlaceRows &place,
			const PlanetCloudMarchRows &rows,
			SDL_GPUTexture *depth,
			SDL_GPUTexture *shadow,
			SDL_GPUTexture *clouds,
			SDL_GPUTexture *cloudDepth
		) const;
		// What `Get` recorded was submitted, or thrown away, and then all is painted again.
		//@{
		void Commit(const void *command);
		void Discard(const void *command);
		//@}
		void Release(SDL_GPUDevice *device);

	  private:
		struct Climate;
		struct Held {
			uint64_t Body = 0, Seen = 0;
			// The picture that is shown, and the one that is painted a face at a time.
			//@{
			std::array<SDL_GPUTexture *, 2> Covers{};
			uint64_t Shown = 0, Painted = 0;
			double ShownTime = 0.0;
			PlanetCloudCoverRows Rows;
			double PaintedTime = 0.0;
			uint32_t Faces = 6;
			//@}
			std::shared_ptr<Climate> Weather;
		};
		void Drop(SDL_GPUDevice *device, Held &held) const;
		void PaintFace(SDL_GPUCommandBuffer *command, Held &held) const;

		std::vector<Held> Worlds;
		SDL_GPUTexture *Noise = nullptr;
		SDL_GPUSampler *Wrapping = nullptr;
		SDL_GPUComputePipeline *NoiseProgram = nullptr, *CoverProgram = nullptr, *ShadowProgram = nullptr,
							   *MarchProgram = nullptr;
		bool NoiseMade = false, Refused = false;
		// The command that something was painted in, until it is submitted.
		const void *Pending = nullptr;
	};
}
