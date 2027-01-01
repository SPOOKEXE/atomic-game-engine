#pragma once

// arch-waiver public-header: forward presentation packet API. WorldView.hpp
// embeds WeatherEffectsFrame in camera packets consumed by client and Studio.

// Camera-local weather consumers reuse generic particles, placed fog and ribbons.
// These copied presentation values never feed the authoritative weather solver.
// @tier L12 · client

#include <engine/render/Renderer.hpp>
#include <engine/weather/Consumers.hpp>
#include <engine/weather/Overhead.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <optional>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	// Sky light reaching one camera through the cloud above it. `Cloud` is kept for
	// the tick and layer named by the keys; `Share` eases towards what it gives, so
	// neither a weather tick nor a new checkpoint steps the light.
	struct SkyShade {
		std::optional<weather::OverheadCloud> Cloud;
		// 1 leaves the authored `OutdoorAmbient` as it is.
		float Share = 1.0f;
		bool Active = false;
		// What `Cloud` was read from, and the eye and world seconds of the last frame.
		//@{
		ecs::Entity Provider = ecs::NULL_ENTITY;
		uint32_t Definition = 0;
		uint64_t World = 0;
		uint64_t Epoch = 0;
		uint64_t Tick = 0;
		core::Vector3 EyeMetres;
		double Seconds = 0.0;
		//@}
	};

	// What the clouds of a planet drop on one camera. It follows `scene::PlanetWeather` at the eye within
	// a few seconds, so nothing begins or ends at once.
	struct PlanetFall {
		// Millimetres of water an hour.
		float Rain = 0.0f, Snow = 0.0f;
		// The way it falls, of length one.
		core::Vector3 Along{0.0f, -1.0f, 0.0f};
		// The eye of the last frame from the world's zero, and that world and its seconds.
		//@{
		world::WorldPoint Eye;
		uint64_t World = 0;
		double Seconds = 0.0;
		//@}
		// Whether `WeatherEffectsFrame::Precipitation` is what falls here, or nothing for want of open sky.
		bool Collected = false;
		bool Falls() const {
			return Rain + Snow > 0.0f;
		}
	};

	// One reusable camera packet. Cache keys describe derived presentation work.
	struct WeatherEffectsFrame {
		// Separate weather population preserves an authored generic particle field.
		std::optional<GpuParticleFieldView> Precipitation;
		// Weather response applied to a copy of authored lighting.
		scene::WorldLighting Lighting;
		// Whether `Lighting` replaces the view's own lighting.
		bool HasLighting = false;
		// Prepared camera response samples, refreshed on bounded maintenance.
		std::optional<weather::ConsumerSample> Sample;
		// Ground condensate is one separate participating medium.
		std::optional<scene::VolumeState> Fog;
		// Sky light lost to the cloud overhead, already applied to `Lighting`.
		SkyShade Shade;
		PlanetFall Fall;
		// Last rebuilt semantic packet and camera/geometry cache keys.
		//@{
		uint64_t Signature = 0;
		uint64_t World = 0;
		uint64_t Tick = 0;
		uint64_t Epoch = 0;
		uint64_t Geometry = 0;
		// The rows `Geometry` was read from, and their `View::InstanceRevision`.
		std::span<const scene::DrawInstance> GeometryRows;
		uint64_t GeometryRevision = 0;
		uint32_t Definition = 0;
		core::Vector3 CentreMetres;
		//@}
	};

	// First intersection with the published oriented opaque bounds. Mesh bounds
	// deliberately over-occlude instead of allowing precipitation through a roof.
	[[nodiscard]] std::optional<float> WeatherGeometryHit(
		std::span<const scene::DrawInstance> geometry,
		core::Vector3 originMetres,
		core::Vector3 velocityMetresPerSecond,
		float maximumSeconds
	);
	// Copies near-weather emission and terrain-relative fog; appends current
	// deterministic discharge ribbons and lights to existing authored geometry.
	// Dims `OutdoorAmbient` by the cloud above the camera. `Direct` stays whole, since
	// the cloud shadow pass darkens the sun per pixel, and so does `Ambient`, which is
	// the light indoors too.
	void CollectWeatherEffects(
		ecs::Store &store,
		const View &view,
		WeatherEffectsFrame &frame,
		effects::RibbonBuffer &ribbons,
		std::vector<SceneLight> &lights
	);
}
