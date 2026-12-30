#include "weather/WeatherShadows.hpp"

#include "pipeline/RenderCounters.hpp"
#include "weather/DomeCloudShadows.hpp"
#include "weather/WeatherGpu.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/weather/Consumers.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <utility>

namespace engine::render {
	namespace {
		constexpr float MINIMUM_SUN_HEIGHT = .025f;
		constexpr float FULL_SUN_HEIGHT = .12f;
		constexpr float MAXIMUM_FOOTPRINT_RATIO = 4.0f;
		// A held map lags a turning sun by at most this angle and a changing cover
		// by this fraction of its optical depth. At 0.1 degrees the shadow of a
		// 1.2 km cloud top under a 50 degree sun moves about 3.5 m, under half a
		// texel of the 256 texel, 2 km map; a 1 percent optical depth change moves
		// transmittance by under 0.004.
		constexpr float HELD_SUN_COSINE = 0.99999848f;
		constexpr float HELD_DENSITY_FRACTION = 0.01f;

		// The look's drawn band, or the weather's own when the look has none.
		glm::vec4 DrawnVertical(const WeatherLook &look, const scene::WeatherCompute &controls) {
			if (look.Vertical.w > look.Vertical.z) return look.Vertical;
			return {
				1.0f, 0.0f, controls.BaseHeightMetres, controls.BaseHeightMetres + controls.ThicknessMetres
			};
		}

		// `CloudShadowRequest::Slot` of a map whose view stopped reading maps.
		constexpr size_t NO_VIEW = SIZE_MAX;

		// The size of a map, and what one texel of `ResourceFormat::RGBA16F` takes.
		//@{
		uint32_t MapResolution(const scene::WeatherCompute &controls) {
			return std::bit_floor(std::clamp(controls.ShadowResolution, 32u, 2048u));
		}
		uint32_t MapCascades(const scene::WeatherCompute &controls) {
			return std::clamp(controls.ShadowCascades, 1u, WEATHER_SHADOW_CASCADES);
		}
		constexpr uint64_t MAP_TEXEL_BYTES = 8;
		//@}

		uint64_t Mix(uint64_t signature, float value) {
			return scene::MixSignature(signature, std::bit_cast<uint32_t>(value));
		}

		struct WeatherShadowMapUniforms {
			WeatherShadowLightingUniforms Lighting;
			glm::vec4 Minimum;
			glm::vec4 Maximum;
			glm::uvec4 Quality;
			glm::vec4 OpticalError;
			WeatherGpuUniforms Field;
			// `WeatherLook::Texture`.
			glm::vec4 Texture;
			// `WeatherLook::Vertical`: the drawn band and its map to canonical height.
			glm::vec4 Vertical;
		};
		static_assert(sizeof(WeatherShadowMapUniforms) == 512);
	}

	WeatherShadowPlan PlaceCloudShadow(
		const scene::WeatherCompute &controls,
		core::Vector3 sunDirection,
		std::span<const WeatherResidencyView> views,
		const WeatherLook &look
	) {
		WeatherShadowPlan plan;
		plan.Look = look;
		plan.Look.Vertical = DrawnVertical(look, controls);
		if (!controls.ShadowsEnabled || !(controls.ShadowStrength > 0) ||
			!(controls.ShadowDistanceMetres > 0) || views.empty())
			return plan;
		const float length = sunDirection.Magnitude();
		if (!(length > 0) || !std::isfinite(length)) return plan;
		const core::Vector3 toSun = sunDirection * (-1.0f / length);
		if (!(toSun.Y > MINIMUM_SUN_HEIGHT)) return plan;

		core::Vector3 centre{};
		float minimumHeight = views.front().View.CameraPositionMetres.Y;
		for (const auto &view : views) {
			const auto &position = view.View.CameraPositionMetres;
			if (!std::isfinite(position.X) || !std::isfinite(position.Y) || !std::isfinite(position.Z))
				return plan;
			centre = centre + position * (1.0f / static_cast<float>(views.size()));
			minimumHeight = std::min(minimumHeight, position.Y);
		}
		float viewSpread = 0;
		for (const auto &view : views) {
			const auto offset = view.View.CameraPositionMetres - centre;
			viewSpread = std::max(viewSpread, std::max(std::abs(offset.X), std::abs(offset.Z)));
		}
		minimumHeight = std::floor(minimumHeight / controls.CellSizeMetres) * controls.CellSizeMetres;
		const float radius =
			std::ceil((controls.ShadowDistanceMetres + viewSpread) / controls.CellSizeMetres) *
			controls.CellSizeMetres;
		// The drawn layer, which the cloud's look may move and stretch.
		const float cloudBottom = plan.Look.Vertical.z;
		const float cloudTop = plan.Look.Vertical.w;
		// Receiver elevation is projected along the same sunlight ray as the map.
		// Limit the low-sun footprint and fade the whole contribution before it becomes unbounded.
		const float casterShift = std::max(cloudTop - minimumHeight, 0.0f) *
								  std::sqrt(toSun.X * toSun.X + toSun.Z * toSun.Z) / toSun.Y;
		const float footprintCap = radius * MAXIMUM_FOOTPRINT_RATIO;
		const float footprintFade = std::clamp(2.0f - casterShift / footprintCap, 0.0f, 1.0f);
		const float angleFade =
			std::clamp((toSun.Y - MINIMUM_SUN_HEIGHT) / (FULL_SUN_HEIGHT - MINIMUM_SUN_HEIGHT), 0.0f, 1.0f);
		if (!(footprintFade > 0 && angleFade > 0)) return plan;
		plan.Resolution = MapResolution(controls);
		plan.Cascades = MapCascades(controls);
		const float bottomTravel = std::max(cloudBottom - minimumHeight, 0.0f) / toSun.Y;
		const float mapCentreX = centre.X + toSun.X * bottomTravel;
		const float mapCentreZ = centre.Z + toSun.Z * bottomTravel;
		const float mapRadius =
			std::ceil((radius + std::min(casterShift, footprintCap)) / controls.CellSizeMetres) *
			controls.CellSizeMetres;
		for (uint32_t cascade = 0; cascade < plan.Cascades; ++cascade) {
			const float cascadeRadius = std::ldexp(mapRadius, -int(plan.Cascades - cascade - 1));
			const float texel = cascadeRadius * 2.0f / plan.Resolution;
			plan.Lighting.Regions[cascade] = {
				std::floor(mapCentreX / texel) * texel,
				std::floor(mapCentreZ / texel) * texel,
				cascadeRadius,
				.5f / plan.Resolution
			};
		}
		plan.Lighting.Controls = {
			std::clamp(controls.ShadowStrength, 0.0f, 1.0f), cloudBottom, cloudTop, float(plan.Cascades)
		};
		plan.Lighting.ToSun = {toSun.X, toSun.Y, toSun.Z, radius};
		// The distance fade follows the same snapped domain as the retained map.
		const auto &outer = plan.Lighting.Regions[plan.Cascades - 1];
		plan.Lighting.Receiver = {
			outer.x - toSun.X * bottomTravel,
			outer.y - toSun.Z * bottomTravel,
			minimumHeight,
			angleFade * footprintFade
		};
		const float heightTravel = (cloudTop - cloudBottom) / toSun.Y;
		const float padding = controls.CellSizeMetres * 2.0f;
		// Casters demand field residency, so their heights are canonical.
		plan.Casters = {
			{outer.x - outer.z + std::min(0.0f, toSun.X * heightTravel) - padding,
			 controls.BaseHeightMetres - padding,
			 outer.y - outer.z + std::min(0.0f, toSun.Z * heightTravel) - padding},
			{outer.x + outer.z + std::max(0.0f, toSun.X * heightTravel) + padding,
			 controls.BaseHeightMetres + controls.ThicknessMetres + padding,
			 outer.y + outer.z + std::max(0.0f, toSun.Z * heightTravel) + padding}
		};
		plan.Enabled = true;
		return plan;
	}

	uint64_t FoldCloudShadowPlacement(uint64_t signature, const WeatherShadowPlan &plan) {
		signature = scene::MixSignature(signature, plan.Resolution);
		for (const auto &region : plan.Lighting.Regions)
			for (uint32_t lane = 0; lane < 4; ++lane)
				signature = Mix(signature, region[lane]);
		for (const auto vector : {plan.Lighting.Controls, plan.Lighting.ToSun, plan.Lighting.Receiver})
			for (uint32_t lane = 0; lane < 4; ++lane)
				signature = Mix(signature, vector[lane]);
		return signature;
	}

	WeatherShadowPlan BuildWeatherShadowPlan(
		const scene::WeatherCompute &controls,
		const WeatherGpuInputs &inputs,
		core::Vector3 sunDirection,
		float appearanceDensity,
		uint64_t timelineRevision,
		std::span<const WeatherResidencyView> views,
		const WeatherLook &look
	) {
		WeatherShadowPlan plan = PlaceCloudShadow(controls, sunDirection, views, look);
		plan.Sun = sunDirection;
		plan.Density = appearanceDensity;
		plan.Enabled = plan.Enabled && controls.Enabled && appearanceDensity > 0;
		if (!plan.Enabled) return plan;
		const uint64_t interval = std::max<uint64_t>(
			1, uint64_t(std::ceil(std::max(controls.ShadowUpdateSeconds, 0.0f) * controls.TickRate))
		);
		// Changes to lighting, domain and definitions invalidate immediately. Motion is rate-limited.
		auto definitionWords = inputs.Uniforms;
		definitionWords.Time = {0, 0, 0, inputs.Time.Revision};
		definitionWords.Phase = {};
		uint64_t signature = scene::MixSignature(timelineRevision, WeatherSignature(definitionWords));
		signature = scene::MixSignature(signature, inputs.Compiled.Definition.Seed);
		signature = scene::MixSignature(signature, inputs.Compiled.Definition.LayerKey);
		signature = scene::MixSignature(signature, inputs.Time.Revision);
		signature = scene::MixSignature(signature, inputs.Time.PhaseTick / interval);
		signature = Mix(signature, appearanceDensity);
		// The look's drift is motion, refreshed with the field's own.
		signature = scene::MixSignature(signature, look.Profile);
		signature = scene::MixSignature(signature, look.SeedKey);
		signature = Mix(signature, look.Texture.x);
		signature = Mix(signature, look.Texture.y);
		for (uint32_t lane = 0; lane < 4; ++lane)
			signature = Mix(signature, plan.Look.Vertical[lane]);
		signature = Mix(signature, controls.CondensateScale);
		signature = Mix(signature, controls.LodError);
		plan.Signature = FoldCloudShadowPlacement(signature, plan);
		return plan;
	}

	bool
	HoldsCloudShadowLighting(core::Vector3 heldSun, float heldDensity, core::Vector3 sun, float density) {
		if (heldSun == sun && heldDensity == density) return true;
		if (!(heldDensity > 0) || !(density > 0)) return false;
		if (!(std::abs(density - heldDensity) <= HELD_DENSITY_FRACTION * heldDensity)) return false;
		const float lengths = heldSun.Magnitude() * sun.Magnitude();
		return lengths > 0 && std::isfinite(lengths) && heldSun.Dot(sun) >= HELD_SUN_COSINE * lengths;
	}

	CloudShadowRequest
	CloudShadowRequestOf(const scene::Environment &environment, core::Vector3 sun, size_t slot) {
		CloudShadowRequest request{.Slot = slot};
		if (!CloudCastsShadow(environment)) return request;
		const auto &controls = environment.Weather;
		const auto &volume = environment.CloudVolume;
		request.Sun = sun;
		request.Density =
			environment.CloudLayer.Density * std::clamp(environment.CloudLayer.Cover, 0.0f, 1.0f);
		uint64_t settings = DomeCloudCastsShadow(environment) ? 2 : 1;
		for (const float value : {
				 controls.ShadowStrength,
				 controls.ShadowDistanceMetres,
				 controls.ShadowUpdateSeconds,
				 volume.CellSize,
				 volume.Detail,
				 volume.Height,
				 volume.Thickness,
			 })
			settings = Mix(settings, value);
		for (const uint32_t value :
			 {controls.ShadowResolution, controls.ShadowCascades, uint32_t(volume.Shader), volume.Seed})
			settings = scene::MixSignature(settings, value);
		request.Settings = settings;
		const uint64_t resolution = MapResolution(controls);
		request.Bytes = resolution * resolution * MapCascades(controls) * MAP_TEXEL_BYTES;
		return request;
	}

	bool MayShareStaleShadow(const CloudShadowRequest &previous, const CloudShadowRequest &next) {
		return previous.Settings == next.Settings &&
			   (previous.Slot == next.Slot ||
				HoldsCloudShadowLighting(previous.Sun, previous.Density, next.Sun, next.Density));
	}

	// How differently a map is lit from what `next` asks for. The sun weighs most, as it
	// moves the shadows; other settings only decide between maps with the same light.
	static float CloudShadowDistance(const CloudShadowRequest &map, const CloudShadowRequest &next) {
		const float lengths = map.Sun.Magnitude() * next.Sun.Magnitude();
		const float turned = lengths > 0 ? 1.0f - map.Sun.Dot(next.Sun) / lengths : 1.0f;
		return turned + std::abs(map.Density - next.Density) + (map.Settings == next.Settings ? 0 : .01f);
	}

	ShownCloudShadow ShowCloudShadowMap(
		WeatherShadowCache &shown,
		std::vector<WeatherShadowCache> &others,
		const CloudShadowRequest &next,
		uint64_t frame
	) {
		enum Fit { None, Own, Alike, OwnAlike };
		const auto fit = [&](const WeatherShadowCache &map) {
			if (map.Asked.Settings == 0) return None;
			const bool own = map.Asked.Slot == next.Slot;
			const bool alike =
				map.Asked.Settings == next.Settings &&
				HoldsCloudShadowLighting(map.Asked.Sun, map.Asked.Density, next.Sun, next.Density);
			if (alike) return own ? OwnAlike : Alike;
			// One that has lit another view of this frame is not to be filled again.
			return own && map.UsedFrame != frame ? Own : None;
		};
		Fit best = fit(shown);
		size_t chosen = others.size();
		for (size_t index = 0; index < others.size(); index++) {
			const Fit candidate = fit(others[index]);
			if (candidate <= best) continue;
			best = candidate;
			chosen = index;
		}

		ShownCloudShadow result;
		if (chosen != others.size()) {
			std::swap(shown, others[chosen]);
		} else if (best == None && shown.Asked.Settings != 0) {
			others.push_back(std::exchange(shown, {}));
		}
		const auto drop = [&](std::vector<WeatherShadowCache>::iterator map) {
			if (map->Texture != nullptr) result.Dropped.push_back(map->Texture);
			others.erase(map);
		};
		// A new map, or one that is filled again at another size, has to fit beside the others.
		if (best == None || best == Own) {
			const auto fits = [&] {
				uint64_t bytes = next.Bytes;
				for (const WeatherShadowCache &map : others)
					bytes += map.Asked.Bytes;
				return others.size() < MAXIMUM_CLOUD_SHADOW_MAPS && bytes <= MAXIMUM_CLOUD_SHADOW_BYTES;
			};
			while (!others.empty() && !fits()) {
				const auto oldest = std::ranges::min_element(others, {}, &WeatherShadowCache::UsedFrame);
				if (oldest->UsedFrame + UNUSED_CLOUD_SHADOW_FRAMES >= frame) break;
				drop(oldest);
			}
			if (!others.empty() && !fits()) {
				if (shown.Texture != nullptr) result.Dropped.push_back(shown.Texture);
				const auto nearest = std::ranges::min_element(others, {}, [&](const WeatherShadowCache &map) {
					return CloudShadowDistance(map.Asked, next);
				});
				// Whose map it is and when that view last used it stay as they were, so it
				// makes room once its owner is gone.
				shown = std::move(*nearest);
				others.erase(nearest);
				result.Borrowed = true;
				return result;
			}
		}
		result.MayBeStale = best != None && MayShareStaleShadow(shown.Asked, next);
		// A map nobody owns becomes the view's own, so it can change along with the view.
		// A view owns one map: what it had is left to the views that still use it.
		if (best != Alike || shown.Asked.Slot == NO_VIEW) {
			for (WeatherShadowCache &map : others)
				if (map.Asked.Slot == next.Slot) map.Asked.Slot = NO_VIEW;
			shown.Asked = next;
		}
		shown.UsedFrame = frame;

		const auto oldest = std::ranges::min_element(others, {}, &WeatherShadowCache::UsedFrame);
		if (oldest != others.end() && oldest->UsedFrame + IDLE_CLOUD_SHADOW_FRAMES < frame) drop(oldest);
		return result;
	}

	void LeaveCloudShadowMaps(WeatherShadowCache &shown, std::span<WeatherShadowCache> others, size_t slot) {
		const auto leave = [slot](WeatherShadowCache &map) {
			if (map.Asked.Slot != slot) return;
			map.Asked.Slot = NO_VIEW;
			map.UsedFrame = 0;
		};
		leave(shown);
		std::ranges::for_each(others, leave);
	}

	size_t AppendWeatherShadowDemand(
		std::span<WeatherResidencyView> views, size_t count, const WeatherShadowPlan &plan, uint64_t layerKey
	) {
		if (!plan.Enabled) return count;
		WeatherResidencyView demand;
		demand.View.Key = scene::MixSignature(layerKey, 0x636c6f7564736864ull);
		demand.View.CameraPositionMetres = plan.Casters.Centre();
		demand.ProjectionPixelsPerRadian = float(plan.Resolution);
		const auto extent = plan.Casters.Size();
		demand.MaximumDistanceMetres = .5f * extent.Magnitude();
		if (count < views.size() && count < weather::MAXIMUM_RESIDENCY_VIEWS) {
			views[count] = demand;
			return count + 1;
		} else {
			Count(RenderCounter::WeatherShadowRefusedDemands, 1);
			return count;
		}
	}

	bool RecordWeatherShadows(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUBuffer *cells,
		SDL_GPUBuffer *pages,
		SDL_GPUTexture *destination,
		const WeatherShadowPlan &plan,
		const WeatherGpuInputs &inputs,
		const scene::WeatherCompute &controls,
		float appearanceDensity,
		SDL_GPUBuffer *clock
	) {
		ENGINE_PROFILE_CAT("weather cloud shadows", core::ProfileCategory::Weather);
		ENGINE_DELTA("render.weather.shadows.map");
		if (!command || !pipeline || !cells || !pages || !destination || !plan.Enabled) return false;
		// A horizon layer casts around the receivers rather than around the extent.
		const core::Vector3 casters = plan.Casters.Centre();
		const glm::vec4 span = WeatherHorizontalSpan(controls, {casters.X, casters.Y, casters.Z});
		const glm::vec4 vertical = DrawnVertical(plan.Look, controls);
		WeatherShadowMapUniforms uniforms{
			.Lighting = plan.Lighting,
			.Minimum = {span.x, vertical.z, span.y, controls.CellSizeMetres},
			.Maximum =
				{span.z,
				 vertical.w,
				 span.w,
				 weather::ExtinctionPerMetre(controls.CondensateScale) * appearanceDensity},
			.Quality = {plan.Resolution, plan.Cascades, 64, inputs.Stateful ? 1u : 0u},
			.OpticalError =
				{controls.LodError,
				 weather::ExtinctionPerMetre(controls.CondensateScale) * appearanceDensity *
					 (vertical.w - vertical.z) / plan.Lighting.ToSun.y,
				 static_cast<float>(plan.Look.Profile),
				 std::bit_cast<float>(plan.Look.SeedKey)},
			.Field = inputs.Uniforms,
			.Texture = plan.Look.Texture,
			.Vertical = vertical
		};
		if (clock && uniforms.Field.Phase.z != UINT32_MAX) {
			uniforms.Field.Time = {};
			uniforms.Field.Phase = {0, 0, 1, uniforms.Field.Phase.w};
		}
		SDL_GPUStorageTextureReadWriteBinding output{};
		output.texture = destination;
		output.cycle = true;
		auto *pass = SDL_BeginGPUComputePass(command, &output, 1, nullptr, 0);
		if (!pass) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		SDL_GPUBuffer *buffers[]{cells, pages, clock ? clock : pages};
		SDL_BindGPUComputeStorageBuffers(pass, 0, buffers, 3);
		SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
		SDL_DispatchGPUCompute(pass, (plan.Resolution + 7) / 8, (plan.Resolution * plan.Cascades + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		Count(RenderCounter::WeatherShadowDispatches, 1);
		Count(
			RenderCounter::WeatherShadowTexels, uint64_t(plan.Resolution) * plan.Resolution * plan.Cascades
		);
		return true;
	}
}
