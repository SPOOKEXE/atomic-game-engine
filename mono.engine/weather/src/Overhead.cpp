#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/weather/Overhead.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/weather/StatefulRuntime.hpp>

#include <algorithm>
#include <cmath>

namespace engine::weather {
	namespace {
		constexpr float SCATTERING_ASYMMETRY = 0.85f;
		constexpr int32_t PATCH_RADIUS = OVERHEAD_COLUMNS / 2;
		// A viewer is at most half a spacing from the middle column, so the nearest column
		// outside the patch is this many spacings away and the weight must be zero there.
		constexpr float WEIGHT_RADIUS = PATCH_RADIUS + 0.5f;
		constexpr size_t PATCH_CELLS = size_t{OVERHEAD_COLUMNS} * OVERHEAD_COLUMNS * OVERHEAD_SLICES;

		std::optional<std::array<int32_t, 2>> CentreOf(core::Vector3 position, float spacing, float offset) {
			std::array<int32_t, 2> centre;
			const std::array<float, 2> axes{position.X, position.Z};
			for (size_t axis = 0; axis < 2; ++axis) {
				const double column = std::floor((static_cast<double>(axes[axis]) - offset) / spacing + 0.5);
				// Half the integer range leaves room for the patch and its cell coordinates.
				if (!std::isfinite(column) || std::abs(column) > INT32_MAX / 2) return std::nullopt;
				centre[axis] = static_cast<int32_t>(column);
			}
			return centre;
		}

		// An empty patch around a position and the canonical cell each of its entries reads.
		// Sky light arrives from as far sideways as the cloud is high, which sets the reach.
		struct Patch {
			OverheadCloud Cloud;
			std::array<CellCoordinate, PATCH_CELLS> Cells;
		};
		std::optional<Patch> PatchAround(const scene::WeatherCompute &controls, core::Vector3 position) {
			const float cell = controls.CellSizeMetres;
			const float reach = std::max(controls.BaseHeightMetres, controls.ThicknessMetres);
			const double spacingCells = std::max(1.0, std::round(double(reach) / (WEIGHT_RADIUS * cell)));
			const double baseCell = std::floor(double(controls.BaseHeightMetres) / cell);
			const double layerCells = std::max(1.0, std::ceil(double(controls.ThicknessMetres) / cell));
			Patch patch;
			auto &cloud = patch.Cloud;
			cloud.SpacingMetres = static_cast<float>(spacingCells * cell);
			cloud.OffsetMetres = 0.5f * cell;
			cloud.BaseMetres = static_cast<float>(baseCell * cell);
			cloud.SliceMetres = static_cast<float>(layerCells * cell / OVERHEAD_SLICES);
			const auto centre = CentreOf(position, cloud.SpacingMetres, cloud.OffsetMetres);
			if (!centre) return std::nullopt;
			cloud.Centre = *centre;
			size_t entry = 0;
			for (int32_t z = -PATCH_RADIUS; z <= PATCH_RADIUS; ++z)
				for (int32_t x = -PATCH_RADIUS; x <= PATCH_RADIUS; ++x) {
					const double cellX = (double(cloud.Centre[0]) + x) * spacingCells;
					const double cellZ = (double(cloud.Centre[1]) + z) * spacingCells;
					if (std::abs(cellX) > INT32_MAX || std::abs(cellZ) > INT32_MAX) return std::nullopt;
					for (uint32_t slice = 0; slice < OVERHEAD_SLICES; ++slice) {
						const double height =
							baseCell + std::floor((slice + 0.5) * layerCells / OVERHEAD_SLICES);
						patch.Cells[entry++] = {
							static_cast<int32_t>(cellX),
							static_cast<int32_t>(height),
							static_cast<int32_t>(cellZ)
						};
					}
				}
			return patch;
		}

		// Whether a cell's centre is outside the extent a bounded layer draws.
		bool OutsideExtent(const scene::WeatherCompute &controls, CellCoordinate cell) {
			const auto outside = [&](int32_t coordinate, float extent) {
				return std::abs((double(coordinate) + 0.5) * controls.CellSizeMetres) > extent * 0.5;
			};
			return outside(cell.X, controls.ExtentMetres.X) || outside(cell.Z, controls.ExtentMetres.Z);
		}
	}

	bool OverheadCloud::Covers(core::Vector3 positionMetres) const {
		return CentreOf(positionMetres, SpacingMetres, OffsetMetres) == Centre;
	}

	float SkyLightThrough(float opticalDepth) {
		if (!(opticalDepth > 0.0f)) return 1.0f;
		const float scattered = 0.75f * (1.0f - SCATTERING_ASYMMETRY) * opticalDepth;
		const float transmitted = std::isfinite(scattered) ? 1.0f / (1.0f + scattered) : 0.0f;
		return 1.0f - (1.0f - MINIMUM_SKY_LIGHT) * (1.0f - transmitted);
	}

	std::optional<OverheadCloud> SampleOverheadCloud(
		const CompiledWeather &compiled,
		const WeatherTime &time,
		const scene::WeatherCompute &controls,
		core::Vector3 positionMetres
	) {
		ENGINE_PROFILE_CAT("weather overhead cloud", core::ProfileCategory::Weather);
		if (!scene::ValidWeatherCompute(controls) || time.Revision != compiled.Definition.Revision)
			return std::nullopt;
		auto patch = PatchAround(controls, positionMetres);
		if (!patch) return std::nullopt;
		ENGINE_DELTA("weather.overhead.sample");
		std::array<EncodedCell, PATCH_CELLS> cells;
		if (!EvaluateBatch(compiled.Definition, time, patch->Cells, cells)) return std::nullopt;
		const bool bounded = !scene::PresentsHorizon(controls);
		for (size_t entry = 0; entry < PATCH_CELLS; ++entry) {
			if (bounded && OutsideExtent(controls, patch->Cells[entry])) continue;
			const auto values = Decode(cells[entry]);
			if (!values) return std::nullopt;
			patch->Cloud.ExtinctionPerMetre[entry] =
				ExtinctionPerMetre(values->Condensate * controls.CondensateScale / 255.0f);
		}
		return patch->Cloud;
	}

	std::optional<OverheadCloud>
	QueryOverheadCloud(ecs::Store &store, ecs::Entity provider, core::Vector3 positionMetres) {
		PrepareWeatherRuntime(store);
		const auto *controls = scene::WeatherControlsOf(store, provider);
		if (!controls || !controls->Enabled || !scene::ValidWeatherCompute(*controls)) return std::nullopt;
		if (controls->Mode == scene::WeatherMode::Stateful) {
			auto patch = PatchAround(*controls, positionMetres);
			if (!patch) return std::nullopt;
			std::array<float, PATCH_CELLS> condensate;
			if (!QueryStatefulCondensate(store, provider, patch->Cells, condensate)) return std::nullopt;
			std::transform(
				condensate.begin(),
				condensate.end(),
				patch->Cloud.ExtinctionPerMetre.begin(),
				[](float concentration) { return ExtinctionPerMetre(concentration); }
			);
			return patch->Cloud;
		}
		const auto *cache = store.Resource<WeatherRuntimeCache>();
		const auto layer =
			std::find_if(cache->Layers.begin(), cache->Layers.end(), [&](const auto &prepared) {
				return prepared.Provider == provider;
			});
		const auto *clock = store.Get<scene::WeatherClock>(provider);
		if (!clock || layer == cache->Layers.end() || !layer->Compiled) return std::nullopt;
		const auto time = WeatherTimeOf(*clock);
		if (!time) return std::nullopt;
		return SampleOverheadCloud(*layer->Compiled, *time, *controls, positionMetres);
	}

	float
	SkyLightBelow(const OverheadCloud &cloud, core::Vector3 viewerMetres, float opticalScale, float dimming) {
		if (!std::isfinite(viewerMetres.X) || !std::isfinite(viewerMetres.Y) ||
			!std::isfinite(viewerMetres.Z) || !(opticalScale > 0.0f) || !(dimming > 0.0f))
			return 1.0f;
		// Length of each slice above the viewer. A slice the viewer is inside counts in part.
		std::array<float, OVERHEAD_SLICES> above;
		for (uint32_t slice = 0; slice < OVERHEAD_SLICES; ++slice) {
			const float top = cloud.BaseMetres + static_cast<float>(slice + 1) * cloud.SliceMetres;
			above[slice] = std::clamp(top - viewerMetres.Y, 0.0f, cloud.SliceMetres);
		}
		float weights = 0.0f;
		float blocked = 0.0f;
		size_t entry = 0;
		for (int32_t z = -PATCH_RADIUS; z <= PATCH_RADIUS; ++z)
			for (int32_t x = -PATCH_RADIUS; x <= PATCH_RADIUS; ++x) {
				float depth = 0.0f;
				for (uint32_t slice = 0; slice < OVERHEAD_SLICES; ++slice)
					depth += cloud.ExtinctionPerMetre[entry++] * above[slice];
				const double acrossX = (double(cloud.Centre[0]) + x) +
									   (double(cloud.OffsetMetres) - viewerMetres.X) / cloud.SpacingMetres;
				const double acrossZ = (double(cloud.Centre[1]) + z) +
									   (double(cloud.OffsetMetres) - viewerMetres.Z) / cloud.SpacingMetres;
				const auto nearness = static_cast<float>(std::max(
					0.0, 1.0 - (acrossX * acrossX + acrossZ * acrossZ) / (WEIGHT_RADIUS * WEIGHT_RADIUS)
				));
				const float weight = nearness * nearness;
				weights += weight;
				blocked += weight * (1.0f - SkyLightThrough(depth * opticalScale));
			}
		if (!(weights > 0.0f)) return 1.0f;
		return 1.0f - std::min(dimming, 1.0f) * blocked / weights;
	}
}
