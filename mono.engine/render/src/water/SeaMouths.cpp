// See SeaMouths.hpp.

#include "SeaMouths.hpp"

#include "RoundSea.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/water/RoundMouths.hpp>
#include <engine/water/RoundRivers.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace engine::render {
	namespace {
		// Pixels that a mouth has to be wide to be told of.
		constexpr double MOUTH_LEAST_PIXELS = 6.0;
		// Pixels a steep river is wide where its foam comes in, and where there is all of it.
		constexpr double FOAM_GONE = 4.0, FOAM_WHOLE = 12.0;
		// Two levels are one within so many metres: `RoundMouths` rounds that of a sea.
		constexpr double MOUTH_LEVEL = 0.06;

		glm::dvec3 MouthPlace(const scene::PlanetPlace &place) {
			return {place[0], place[1], place[2]};
		}

		// The share of `row.Colour.a` that earth clears away, `SiltClears` of `river-silt.glsl`.
		float SiltClears(float silt) {
			return glm::mix(0.4f, 1.0f, glm::smoothstep(0.0f, 0.3f, silt));
		}
	}

	void PutMouths(const RoundSeas &seas, const RoundSeaView &view, std::span<RoundSurface> surfaces) {
		const water::RoundWater::Ball &ball = seas.Water->Balls[view.Ball];
		if (ball.Mouths == nullptr || surfaces.empty()) return;
		ENGINE_PROFILE_CAT("mouths in view", core::ProfileCategory::Render);
		const water::RoundMouths &mouths = *ball.Mouths;
		const std::span<const water::RiverMouth> all = mouths.All();
		const RoundAnchor &anchor = seas.Anchors[view.Ball];
		const glm::dvec3 eye = view.Up * (ball.Radius + view.Altitude);
		// Nothing past the horizon of the lowest ground is seen.
		const double low = ball.Radius - 2.0e4;
		const double sees =
			std::acos(std::clamp(low / std::max(ball.Radius + view.Altitude, low), -1.0, 1.0));
		const double pixel = std::max(double(view.View.Images.z), 1.0e-6);
		const graph::Frustum sides = graph::Frustum::FromViewProjection(view.Matrix);
		struct Seen {
			uint32_t Mouth = 0;
			double Pixels = 0.0;
			// How many of them the river itself is wide.
			double Stream = 0.0;
		};
		std::vector<Seen> found;
		// Most of a ball's thousands go here, without a cosine of their own.
		const auto none = float(std::cos(std::min(sees + mouths.Furthest() / ball.Radius, 3.1)) - 1.0e-6);
		const glm::vec3 above(view.Up);
		const std::span<const std::array<float, 3>> ways = mouths.Ways();
		for (uint32_t index = 0; index < ways.size(); ++index) {
			const std::array<float, 3> &near = ways[index];
			if (near[0] * above.x + near[1] * above.y + near[2] * above.z < none) continue;
			const water::RiverMouth &mouth = all[index];
			const glm::dvec3 way = MouthPlace(mouth.Way);
			const double high = glm::dot(way, view.Up);
			const double reach = double(mouth.Reach);
			if (high < std::cos(std::min(sees + reach / ball.Radius, 3.1))) continue;
			const glm::dvec3 at = way * (ball.Radius + mouth.Level);
			const double away = std::max(glm::length(at - eye) - reach, 1.0);
			// Of one without earth no more than its own water shows.
			const double wide = std::max(2.0 * double(mouth.Width), 1.6 * double(mouth.Silt * mouth.Plume));
			const double pixels = wide / (pixel * away);
			if (pixels < MOUTH_LEAST_PIXELS) continue;
			const glm::dvec3 from = at - anchor.Up * ball.Radius;
			const core::Vector3 middle{
				float(glm::dot(from, anchor.AxisX)),
				float(glm::dot(from, anchor.Up)),
				float(glm::dot(from, anchor.AxisZ))
			};
			const core::Vector3 half{mouth.Reach, mouth.Reach, mouth.Reach};
			if (sides.Intersects(core::AABB{middle - half, middle + half}))
				found.push_back({index, pixels, double(mouth.Width) / (pixel * away)});
		}
		if (found.empty()) return;
		std::ranges::sort(found, [](const Seen &a, const Seen &b) {
			return a.Pixels != b.Pixels ? a.Pixels > b.Pixels : a.Mouth < b.Mouth;
		});

		const WaterBodyRow &river = seas.Looks[ball.LakeDress].Row;
		for (RoundSurface &surface : surfaces) {
			const bool sea = surface.Lake == RoundSurface::NO_LAKE;
			const double level = double(surface.Rows.Ball.y);
			SeaMouthRows &rows = surface.Rows.Mouths;
			size_t count = 0;
			double least = MOUTH_LEAST_PIXELS;
			std::array<Seen, MOST_SEA_MOUTHS> kept;
			for (const Seen &seen : found) {
				const water::RiverMouth &mouth = all[seen.Mouth];
				if (mouth.Sea != sea || std::abs(mouth.Level - level) > MOUTH_LEVEL) continue;
				if (count == kept.size()) {
					least = seen.Pixels;
					break;
				}
				kept[count++] = seen;
			}
			size_t put = 0;
			for (const Seen &seen : std::span(kept).first(count)) {
				const water::MouthCourse *const course = mouths.CourseSoon(seen.Mouth);
				if (course == nullptr) continue;
				const water::RiverMouth &mouth = all[seen.Mouth];
				const glm::dvec3 way = MouthPlace(mouth.Way);
				const glm::dvec2 at = anchor.To(way, ball.Radius);
				// Far from the anchor its axes are turned against those of the mouth.
				const glm::dvec2 along = glm::normalize(
					anchor.To(glm::normalize(way + MouthPlace(mouth.AxisX) * 1.0e-5), ball.Radius) - at
				);
				SeaMouthRow &row = rows.Row[put++];
				const float rapids =
					mouth.Rapids * float(glm::smoothstep(FOAM_GONE, FOAM_WHOLE, seen.Stream));
				const glm::vec2 place(at + anchor.Pattern);
				row.Place = {place, mouth.Reach, mouth.Silt};
				row.Axis = {glm::vec2(along), course->Calms, mouth.Speed};
				row.More = {
					mouth.Plume,
					float(glm::smoothstep(least, 1.5 * least, seen.Pixels)),
					mouth.Leaves > 0.0f ? mouth.Falls : mouth.Luck,
					mouth.Leaves > 0.0f ? -mouth.Leaves : rapids
				};
				for (size_t point = 0; point < row.Points.size(); ++point) {
					const water::MouthCourse::Point &here = course->Points[point];
					row.Points[point] = {here.X, here.Z, here.Half, here.Own};
				}
			}
			if (put == 0) continue;
			rows.Colour = river.Colour;
			const float blows = surface.Rows.Wind.w;
			rows.Absorption = glm::vec4(
				glm::vec3(river.Absorption),
				blows > 0.0f ? std::min(glm::length(seas.Looks[ball.LakeDress].Wind) / blows, 4.0f) : 1.0f
			);
			rows.Look = {glm::vec3(river.Look), float(put)};
		}
	}

	bool MouthsArrive(const RoundSeas &seas) {
		return std::ranges::any_of(seas.Water->Balls, [](const water::RoundWater::Ball &ball) {
			return ball.Mouths != nullptr && ball.Mouths->Arriving();
		});
	}

	bool HasRiverLeaving(const SeaMouthRows &rows) {
		return std::ranges::any_of(
			std::span(rows.Row).first(size_t(rows.Look.w)),
			[](const SeaMouthRow &row) { return row.More.w < 0.0f; }
		);
	}

	uint32_t BytesOf(const RoundWaterRows &rows) {
		const size_t left = MOST_SEA_MOUTHS - size_t(rows.Mouths.Look.w);
		return uint32_t(sizeof(RoundWaterRows) - left * sizeof(SeaMouthRow));
	}

	void AddMouth(WaterBodyRow &row, const WaterBodyRow &river, float own, float silt, float out) {
		if (!(own > 0.0f)) return;
		const float held = silt * own;
		row.Colour = glm::mix(row.Colour, river.Colour, own);
		const float more = row.Colour.a * (1.0f - own) * (1.0f - SiltClears(held));
		row.Absorption = glm::vec4(
			glm::mix(glm::vec3(row.Absorption), glm::vec3(river.Absorption), own), row.Absorption.a
		);
		row.Look = glm::vec4(glm::mix(glm::vec3(row.Look), glm::vec3(river.Look), own), row.Look.w);
		AddSilt(row, held);
		// `MOUTH_THIN` and `MOUTH_MILKY` there.
		const float thin =
			glm::smoothstep(0.0f, 0.3f, held) * (1.0f - glm::smoothstep(0.2f, 0.7f, held)) * (1.0f - own);
		const float milky =
			glm::smoothstep(0.0f, 0.15f, held) * (1.0f - glm::smoothstep(0.3f, 0.6f, silt)) * out;
		row.Colour =
			glm::vec4(glm::mix(glm::vec3(row.Colour), glm::vec3(0.028f, 0.092f, 0.082f), thin), row.Colour.a);
		row.Colour = glm::vec4(
			glm::mix(glm::vec3(row.Colour), glm::vec3(0.062f, 0.108f, 0.078f), milky), row.Colour.a
		);
		row.Colour.a += more;
	}

	void AddMouthWithin(
		WaterBodyRow &row, const WaterBodyRow &river, float own, float silt, float out, float down
	) {
		if (!(own > 0.0f)) return;
		const float clear = row.Colour.a, held = own * silt;
		AddMouth(row, river, own, silt, out);
		const float more = std::max(row.Colour.a - clear, 0.0f);
		// `water-underwater.frag` lifts what clear water sends back by three, which would make mud glow: from
		// above it sends back no more than its colour.
		const float lifted = glm::mix(1.0f, 1.0f / 3.0f, glm::smoothstep(0.0f, 0.4f, held));
		row.Colour *= glm::vec4(glm::vec3(lifted * std::exp(-0.12f * more * std::max(down, 0.0f))), 1.0f);
	}

	void AddRivers(
		RoundLens &lens,
		const RoundSeas &seas,
		const core::Vector3 &eye,
		const water::RiverSpot *river,
		float seconds
	) {
		const water::RoundWater::Ball &ball = seas.Water->Nearest(eye);
		const glm::dvec3 from = glm::dvec3(eye.X, eye.Y, eye.Z) - MouthPlace(ball.Middle);
		const double away = glm::length(from);
		const WaterBodyRow &clear = seas.Looks[ball.LakeDress].Row;
		const float down = lens.RestHeight;
		const WaterBodyRow still = lens.Row;
		if (ball.Mouths != nullptr) {
			const glm::dvec3 up = from / away;
			// Of the still water, and not of a river that runs over it.
			const double level = away - ball.Radius + double(down) -
								 (river != nullptr ? std::max(double(river->Over), 0.0) : 0.0);
			const water::RoundMouths::Still mouth = ball.Mouths->At({up.x, up.y, up.z}, level, seconds);
			AddMouthWithin(lens.Row, clear, mouth.Own, mouth.Silt, mouth.Out, down);
		}
		const float shown = river != nullptr ? water::RiverShown(river->Over) : 0.0f;
		if (!(shown > 0.0f)) return;
		WaterBodyRow runs = still;
		AddMouthWithin(runs, clear, 1.0f, river->Silt, 0.0f, down);
		lens.Row.Colour = glm::mix(lens.Row.Colour, runs.Colour, shown);
		lens.Row.Absorption = glm::mix(lens.Row.Absorption, runs.Absorption, shown);
		lens.Row.Look = glm::mix(lens.Row.Look, runs.Look, shown);
		lens.Row.Drying.w = glm::mix(lens.Row.Drying.w, runs.Drying.w, shown);
	}
}
