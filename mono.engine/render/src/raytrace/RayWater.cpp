#include "raytrace/RayWater.hpp"

#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "raytrace/TraceInputs.hpp"
#include "weather/RainGpu.hpp"

#include <engine/render/Renderer.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <bit>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// How large a body looks from `eye`: over one from inside it, and the sea is always round.
		float LooksFrom(const WaterDraw &draw, const glm::vec3 &eye) {
			if (draw.Kind == WaterKind::Ocean) return std::numeric_limits<float>::infinity();
			const glm::vec3 low{draw.Bounds.Minimum.X, draw.Bounds.Minimum.Y, draw.Bounds.Minimum.Z};
			const glm::vec3 high{draw.Bounds.Maximum.X, draw.Bounds.Maximum.Y, draw.Bounds.Maximum.Z};
			const float away = glm::distance(eye, glm::clamp(eye, low, high));
			return glm::length(high - low) / std::max(away, 1e-3f);
		}

		bool IsPlane(WaterKind kind) {
			return kind == WaterKind::Ocean || kind == WaterKind::Rectangle || kind == WaterKind::Ellipse;
		}

		// Up to `most` bodies with a level surface, those that look largest from `eye` first.
		std::vector<size_t> LargestFrom(const WaterSet &set, const glm::vec3 &eye, size_t most) {
			std::vector<std::pair<float, size_t>> seen;
			for (size_t index = 0; index < set.Bodies.size(); ++index) {
				const WaterDraw &draw = set.Bodies[index];
				if (!IsPlane(draw.Kind)) continue;
				// A bed at or over the surface leaves no water, and a broken number no body at all.
				const float depth = draw.Row.Place.w;
				const bool sound = glm::all(glm::lessThan(glm::abs(draw.Row.Place), glm::vec4(1e9f)));
				if (!sound || (draw.Kind != WaterKind::Ocean && !(depth > 0.0f))) continue;
				seen.emplace_back(LooksFrom(draw, eye), index);
			}
			const size_t count = std::min(seen.size(), most);
			std::ranges::partial_sort(
				seen, seen.begin() + ptrdiff_t(count), [](const auto &a, const auto &b) {
					return a.first != b.first ? a.first > b.first : a.second < b.second;
				}
			);
			std::vector<size_t> largest(count);
			std::ranges::transform(
				seen.begin(), seen.begin() + ptrdiff_t(count), largest.begin(), [](const auto &one) {
					return one.second;
				}
			);
			return largest;
		}
	}

	QuietWater QuietWaterOf(const WaterSet *set, const glm::vec3 &eye) {
		QuietWater quiet;
		if (set == nullptr || set->Bodies.empty()) return quiet;
		size_t held = 0;
		// One more, for the sea, whose height alone says what lies in it.
		for (const size_t index : LargestFrom(*set, eye, QuietWater::MOST + 1)) {
			const WaterDraw &draw = set->Bodies[index];
			const WaterBodyRow &row = draw.Row;
			if (draw.Kind == WaterKind::Ocean || held == QuietWater::MOST) continue;
			if (!(row.Extent.x > 0.0f) || !(row.Extent.y > 0.0f)) continue;
			// The ground may lie deeper than the bed that was asked for. A box ends in the air.
			const float depth = row.Place.w * (row.Rows.x > 0.5f ? 1.0f : 2.0f);
			QuietWater::Body &body = quiet.Bodies[held++];
			body.Place = {glm::vec3(row.Place), draw.Kind == WaterKind::Ellipse ? -depth : depth};
			body.Axes = row.Axes / glm::vec4(row.Extent.x, row.Extent.x, row.Extent.y, row.Extent.y);
		}
		return quiet;
	}

	RayWaters PackRayWaters(const WaterSet &set, const glm::vec3 &eye) {
		const std::vector<size_t> seen = LargestFrom(set, eye, MOST_RAY_WATERS);
		const size_t count = seen.size();
		RayWaters waters;
		waters.Counts.x = uint32_t(count);
		waters.Clock.x = set.Seconds;
		for (size_t held = 0; held < count; ++held) {
			const WaterDraw &draw = set.Bodies[seen[held]];
			const WaterBodyRow &row = draw.Row;
			RayWater &body = waters.Bodies[held];
			body.Place = row.Place;
			body.Axes = row.Axes;
			body.Extent = row.Extent;
			body.Lost = {glm::vec3(row.Absorption), row.Colour.a};
			body.Wind = {row.Wind.x, row.Wind.y, row.Look.z, row.Look.y};
			body.Flow = {row.Flow.x, row.Flow.z, 0.0f, 0.0f};
			const float waves = draw.Waves < set.Waves.size() ? row.Flow.w : 0.0f;
			body.Colour = {glm::vec3(row.Colour), waves};
			if (waves > 0.0f)
				std::ranges::copy(
					set.Waves[draw.Waves],
					waters.Waves.begin() + ptrdiff_t(held * size_t(scene::MAX_WATER_WAVES))
				);
		}
		return waters;
	}

	namespace {
		const WaterSet *SetOf(const RendererAccess::Impl &state, const View &view) {
			if (state.Water == nullptr) return nullptr;
			return state.Water->Find(
				view.ParticleWorldName.IsValid() ? view.ParticleWorldName : view.WorldName
			);
		}
	}

	bool RaysMeetAllWater(const RendererAccess::Impl &state, const View &view) {
		const WaterSet *set = SetOf(state, view);
		// To rays water is a level plane, which no sea of a planet is.
		return set == nullptr || (set->Round == nullptr && set->Bodies.size() <= MOST_RAY_WATERS &&
								  std::ranges::all_of(set->Bodies, IsPlane, &WaterDraw::Kind));
	}

	RayWaters RayWatersOf(const RendererAccess::Impl &state, const View &view) {
		if (test_support::RayWaterOff.Armed()) return {};
		const WaterSet *set = SetOf(state, view);
		if (set == nullptr) return {};
		const core::Vector3 eye = view.SeenFrom().Position;
		RayWaters waters = PackRayWaters(*set, {eye.X, eye.Y, eye.Z});
		if (state.ActiveRain != nullptr) waters.Clock.y = state.ActiveRain->Rate;
		return waters;
	}

	uint64_t StillWaterKey(const RayWaters &waters) {
		uint64_t key = MixTrace(0, uint64_t(waters.Counts.x));
		if (waters.Counts.x == 0) return key;
		key = MixTrace(key, std::bit_cast<uint32_t>(waters.Clock.y));
		for (const RayWater &body : std::span(waters.Bodies).first(waters.Counts.x))
			for (const glm::vec4 &value :
				 {body.Place,
				  body.Axes,
				  body.Extent,
				  body.Lost,
				  body.Colour,
				  glm::vec4(0.0f, 0.0f, body.Wind.z, body.Wind.w),
				  body.Flow})
				key = MixTrace(key, value);
		for (const WaterWaveRow &wave : waters.Waves) {
			key = MixTrace(key, wave.Shape);
			key = MixTrace(key, glm::vec4(wave.Motion.x, wave.Motion.y, 0.0f, 0.0f));
		}
		return key;
	}
}
