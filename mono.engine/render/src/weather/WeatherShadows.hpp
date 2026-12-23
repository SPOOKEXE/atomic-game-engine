#pragma once

// Light-ray cloud optical depth, retained independently of visible cloud rays.
// The graph owns the texture; these records only describe its accepted contents.

#include "pipeline/GraphHistory.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "weather/WeatherLook.hpp"
#include "weather/WeatherResidency.hpp"

#include <engine/core/types/AABB.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <array>
#include <optional>

namespace engine::render {

	struct WeatherGpuInputs;

	inline constexpr uint32_t WEATHER_SHADOW_CASCADES = 4;

	// Fragment uniform slot three. Regions are cloud-bottom X/Z centres, radii and half-texel UV padding.
	struct WeatherShadowLightingUniforms {
		std::array<glm::vec4, WEATHER_SHADOW_CASCADES> Regions{};
		// strength, cloud bottom, cloud top, cascade count.
		glm::vec4 Controls{};
		// Unit direction toward the sun; w is the outer receiver radius.
		glm::vec4 ToSun{};
		// Receiver-domain X/Z centre, minimum height, and low-angle quality fade.
		glm::vec4 Receiver{};
	};
	static_assert(sizeof(WeatherShadowLightingUniforms) == 112);

	struct WeatherShadowPlan {
		WeatherShadowLightingUniforms Lighting;
		core::AABB Casters;
		uint32_t Resolution = 0;
		uint32_t Cascades = 0;
		uint64_t Signature = 0;
		// The drawing cloud's look the shadow march applies (profile, texture
		// and seed), so a cloud casts the body the integrator draws.
		WeatherLook Look;
		// The sun direction and appearance density the plan was built from.
		core::Vector3 Sun{};
		float Density = 0;
		bool Enabled = false;
	};

	// What one view's lighting asks of its world's map. `Settings` folds the choices
	// that do not move by themselves and is zero for a view without cloud shadows.
	struct CloudShadowRequest {
		size_t Slot = 0;
		uint64_t Settings = 0;
		core::Vector3 Sun{};
		float Density = 0;
	};

	struct WeatherShadowCache {
		SDL_GPUTexture *Texture = nullptr;
		GraphHistoryGeneration Contents;
		WeatherShadowLightingUniforms Lighting;
		WeatherShadowLightingUniforms PendingLighting;
		// Whether a rebuild is being put off, and the frame it was put off on.
		// See `RecordNodeWeatherShadowMap`.
		bool Deferred = false;
		uint64_t DeferredFrame = 0;
		// The last view recorded with this world. See `MayShareStaleShadow`.
		CloudShadowRequest Asked;
		// The sun and density of the last staged plan. See `HoldsCloudShadowLighting`.
		core::Vector3 HeldSun{};
		float HeldDensity = 0;
		bool Held = false;

		const WeatherShadowLightingUniforms *LightingFor(const void *command) const {
			if (Contents.Pending && Contents.PendingCommand == GpuCommandIdentity(command))
				return &PendingLighting;
			return Contents.Ready ? &Lighting : nullptr;
		}
		void Stage(const WeatherShadowPlan &plan, SDL_GPUTexture *texture, const void *command) {
			Texture = texture;
			PendingLighting = plan.Lighting;
			HeldSun = plan.Sun;
			HeldDensity = plan.Density;
			Held = true;
			Contents.Stage(plan.Signature, command);
		}
		void Commit(const void *command) {
			if (Contents.Pending && Contents.PendingCommand == GpuCommandIdentity(command))
				Lighting = PendingLighting;
			Contents.Commit(command);
		}
		void Discard(const void *command) {
			if (Contents.Pending && (!command || Contents.PendingCommand == GpuCommandIdentity(command))) {
				// A cycled backing selected by an abandoned command cannot certify a retained map.
				Contents.Ready = false;
				Contents.Discard(command);
			}
		}
	};

	// Places the map of any cloud layer: its cascades around the views, in the
	// layer's base plane along the sunlight, and how the lighting reads them. Uses
	// only the shadow settings, cell size and vertical band of `controls`, and
	// leaves `Signature` to the caller. `look` is as `BuildWeatherShadowPlan` takes it.
	[[nodiscard]] WeatherShadowPlan PlaceCloudShadow(
		const scene::WeatherCompute &controls,
		core::Vector3 sunDirection,
		std::span<const WeatherResidencyView> views,
		const WeatherLook &look = {}
	);
	// Folds where the map lies and how it is lit.
	[[nodiscard]] uint64_t FoldCloudShadowPlacement(uint64_t signature, const WeatherShadowPlan &plan);

	// appearanceDensity is the inherited density multiplied by clamped cosmetic cover.
	// look is the drawing cloud's `WeatherLook`, so shadows follow the drawn body;
	// one with an empty drawn band (the default) draws the weather's own band.
	[[nodiscard]] WeatherShadowPlan BuildWeatherShadowPlan(
		const scene::WeatherCompute &controls,
		const WeatherGpuInputs &inputs,
		core::Vector3 sunDirection,
		float appearanceDensity,
		uint64_t timelineRevision,
		std::span<const WeatherResidencyView> views,
		const WeatherLook &look = {}
	);
	// Whether a map built from heldSun and heldDensity may stand in for sun and
	// density. Small turns of the sun and small density changes then wait for the
	// next motion step (`ShadowUpdateSeconds`), as the field's own motion does;
	// larger ones rebuild at once. A script easing the time of day or the cover
	// changes both a little on every frame.
	[[nodiscard]] bool
	HoldsCloudShadowLighting(core::Vector3 heldSun, float heldDensity, core::Vector3 sun, float density);
	[[nodiscard]] CloudShadowRequest
	CloudShadowRequestOf(const scene::Environment &environment, core::Vector3 sun, size_t slot);
	// Whether a map that is out of date for `next` may light it for one frame, given
	// the view recorded before it. Time passing may do that. Views of one world with
	// different lighting may not, or each would show the other's shadows.
	[[nodiscard]] bool
	MayShareStaleShadow(const CloudShadowRequest &previous, const CloudShadowRequest &next);
	// Contributes offscreen casters to the same world page union used by visible rays.
	[[nodiscard]] size_t AppendWeatherShadowDemand(
		std::span<WeatherResidencyView> views, size_t count, const WeatherShadowPlan &plan, uint64_t layerKey
	);
	[[nodiscard]] bool RecordWeatherShadows(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *pages,
		SDL_GPUTexture *destination,
		const WeatherShadowPlan &plan,
		const WeatherGpuInputs &inputs,
		const scene::WeatherCompute &controls,
		float appearanceDensity,
		SDL_GPUBuffer *clock = nullptr
	);
}
