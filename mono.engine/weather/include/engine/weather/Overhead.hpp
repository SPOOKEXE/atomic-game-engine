#pragma once

// How much sky light reaches a viewer through the cloud above them. Canonical
// weather decides the number; a renderer only multiplies its sky ambient by it.
// @tier L8 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/weather/Weather.hpp>

#include <array>
#include <cstdint>
#include <optional>

namespace engine::ecs {
	class Store;
}

namespace engine::weather {
	// Columns along each side of one patch and cells read per column, so a patch is 392 cells.
	//@{
	inline constexpr uint32_t OVERHEAD_COLUMNS = 7;
	inline constexpr uint32_t OVERHEAD_SLICES = 8;
	//@}
	// Share of sky light that always arrives. Light scatters between cloud and ground
	// and enters under the cloud's edge, so full overcast is dim and never black.
	inline constexpr float MINIMUM_SKY_LIGHT = 0.15f;

	// Cloud extinction sampled on world-fixed columns around one viewer. Derived and
	// disposable: it holds for one weather tick and one `Centre`.
	struct OverheadCloud {
		// Extinction in inverse metres, one column's slices together, bottom slice first.
		std::array<float, OVERHEAD_COLUMNS * OVERHEAD_COLUMNS * OVERHEAD_SLICES> ExtinctionPerMetre{};
		// Middle column on X and Z, counted in whole `SpacingMetres` from the world origin.
		std::array<int32_t, 2> Centre{};
		// Distance between columns, position of column zero on both axes, bottom of the
		// layer and height of one slice, in metres.
		//@{
		float SpacingMetres = 1.0f;
		float OffsetMetres = 0.0f;
		float BaseMetres = 0.0f;
		float SliceMetres = 1.0f;
		//@}
		// Whether a viewer here still reads this patch, rather than needing one further along.
		[[nodiscard]] bool Covers(core::Vector3 positionMetres) const;
	};

	// Share of diffuse light through a cloud of vertical optical depth `tau`, 1 at zero:
	//
	//     T = 1 / (1 + 0.75 * (1 - g) * tau),  g = 0.85
	//     share = floor + (1 - floor) * T,     floor = MINIMUM_SKY_LIGHT
	//
	// T is the two-stream transmittance of a cloud that scatters without absorbing,
	// with g the mean cosine of scattering by cloud droplets.
	[[nodiscard]] float SkyLightThrough(float opticalDepth);

	// Samples the columns around a position from the procedural field. Refuses a time from
	// another revision and positions past the lattice. A bounded layer is clear past its extent.
	[[nodiscard]] std::optional<OverheadCloud> SampleOverheadCloud(
		const CompiledWeather &compiled,
		const WeatherTime &time,
		const scene::WeatherCompute &controls,
		core::Vector3 positionMetres
	);

	// `SampleOverheadCloud` for a provider at its accepted tick, in either weather mode.
	// Empty when the provider cannot be queried or is disabled.
	[[nodiscard]] std::optional<OverheadCloud>
	QueryOverheadCloud(ecs::Store &store, ecs::Entity provider, core::Vector3 positionMetres);

	// Share of sky light left at a viewer, 1 with nothing overhead or with `dimming` at 0.
	//
	// Each column's optical depth from the viewer to the layer top goes through
	// `SkyLightThrough`, and the shares average under a weight that reaches zero at the
	// patch edge. The result is therefore continuous in the viewer's position, and a
	// viewer above the layer gets exactly 1.
	//
	// @param opticalScale Multiplies the depth, for a cloud drawn thinner than its weather.
	// @param dimming      `WeatherCompute::AmbientDimming`, 0 to 1.
	[[nodiscard]] float
	SkyLightBelow(const OverheadCloud &cloud, core::Vector3 viewerMetres, float opticalScale, float dimming);
}
