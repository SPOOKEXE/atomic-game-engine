#include "WaterWeather.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/core/types/Spline.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/water/WaterRegion.hpp>
#include <engine/world/WallClock.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace engine::water {
	namespace {
		using core::Vector3;

		// Metres above the surface the wind that raises waves is read at.
		constexpr float WIND_HEIGHT = 10.0f;
		// Guesses at the rest point under a place. Each doubles the digits that
		// are right, and `SLOPE_LIMIT` in `Waves.cpp` keeps the first one close.
		constexpr int INVERSE_STEPS = 4;
		// Slopes, in metres of fall per metre along, where a channel starts to
		// break up and where it is a fall.
		constexpr float RAPID_SLOPE = 0.06f;
		constexpr float FALL_SLOPE = 0.6f;

		float Smooth(float value) {
			const float clamped = std::clamp(value, 0.0f, 1.0f);
			return clamped * clamped * (3.0f - 2.0f * clamped);
		}

		// What is under a place before waves.
		struct RestWater {
			float SurfaceY = 0.0f;
			float Depth = 0.0f;
			float Fade = 1.0f;
			Vector3 Current;
			float Rapids = 0.0f;
		};

		// Metres from a level place to the edge of a rectangle or an ellipse,
		// negative outside. An ellipse's is a first-order estimate, exact at the
		// shore, and the shader's is the same one.
		float EdgeOf(const CompiledWater &water, float x, float z) {
			const Vector3 offset{x - water.Position.X, 0.0f, z - water.Position.Z};
			const float across = std::fabs(offset.Dot(water.AxisX));
			const float along = std::fabs(offset.Dot(water.AxisZ));
			const float halfX = std::max(water.Settings.Size.X * 0.5f, 0.001f);
			const float halfZ = std::max(water.Settings.Size.Z * 0.5f, 0.001f);
			if (water.Settings.Shape == scene::WaterShape::Rectangle)
				return std::min(halfX - across, halfZ - along);
			const float u = across / halfX, v = along / halfZ;
			const float radius = std::sqrt(u * u + v * v);
			if (radius < 0.0001f) return std::min(halfX, halfZ);
			const float slope = std::sqrt(u * u / (halfX * halfX) + v * v / (halfZ * halfZ)) / radius;
			return (1.0f - radius) / slope;
		}

		std::optional<RestWater> RestInChannel(const CompiledWater &water, float x, float z) {
			const std::vector<ChannelSection> &channel = water.Channel;
			size_t nearest = 0;
			float nearestShare = 0.0f, nearestSquared = std::numeric_limits<float>::infinity();
			for (size_t index = 0; index + 1 < channel.size(); index++) {
				const Vector3 &from = channel[index].Centre;
				const float runX = channel[index + 1].Centre.X - from.X;
				const float runZ = channel[index + 1].Centre.Z - from.Z;
				const float run = runX * runX + runZ * runZ;
				if (!(run > 0.0f)) continue;
				const float share = std::clamp(((x - from.X) * runX + (z - from.Z) * runZ) / run, 0.0f, 1.0f);
				const float offX = x - from.X - runX * share, offZ = z - from.Z - runZ * share;
				const float squared = offX * offX + offZ * offZ;
				if (squared < nearestSquared) {
					nearestSquared = squared;
					nearest = index;
					nearestShare = share;
				}
			}
			if (!std::isfinite(nearestSquared)) return std::nullopt;
			const ChannelSection &a = channel[nearest], &b = channel[nearest + 1];
			const auto mix = [&](float from, float to) { return from + (to - from) * nearestShare; };
			const Vector3 centre = a.Centre + (b.Centre - a.Centre) * nearestShare;
			const Vector3 right = (a.Right + (b.Right - a.Right) * nearestShare).Unit();
			const float off = (x - centre.X) * right.X + (z - centre.Z) * right.Z;
			const float half = mix(a.HalfWidth, b.HalfWidth);
			// Past a bank, or beyond an end of the channel.
			const float slack = 0.01f * half + 0.001f;
			if (std::fabs(off) > half || nearestSquared - off * off > slack * slack + half * half * 0.001f)
				return std::nullopt;
			RestWater rest;
			rest.SurfaceY = centre.Y;
			// A rounded bed, deepest in the middle.
			const float side = off / half;
			rest.Depth = mix(a.Depth, b.Depth) * (1.0f - side * side);
			rest.Fade = ShoreFadeAt(half - std::fabs(off), std::min(water.Settings.ShoreFade, half));
			// Slower along the banks than in the middle.
			rest.Current = (a.Along + (b.Along - a.Along) * nearestShare).Unit() *
						   (mix(a.Speed, b.Speed) * (1.0f - 0.7f * side * side));
			rest.Rapids = mix(a.Rapids, b.Rapids);
			return rest;
		}

		std::optional<RestWater> RestAt(const CompiledWater &water, float x, float z) {
			if (water.Settings.Shape == scene::WaterShape::River) return RestInChannel(water, x, z);
			RestWater rest;
			rest.SurfaceY = water.SurfaceY;
			rest.Depth = std::max(water.SurfaceY - water.Position.Y + water.Settings.Size.Y, 0.0f);
			if (water.Settings.Shape == scene::WaterShape::Ocean) return rest;
			const float edge = EdgeOf(water, x, z);
			if (edge < 0.0f) return std::nullopt;
			rest.Fade = ShoreFadeAt(edge, water.Settings.ShoreFade);
			return rest;
		}

		// Water thinner than this, in metres, is damp ground.
		constexpr float SHOWN_WATER = 1.0e-3f;

		// The water in a simulated body's cells over a place. The surface runs
		// straight between the middles of wet cells, as it is drawn.
		std::optional<WaterSample> InCells(const CompiledWater &water, const Vector3 &place) {
			const WaterRegion &region = *water.Cells;
			const ShallowGrid &grid = region.Grid;
			const float x = (place.X - region.Corner.X) / grid.CellMetres;
			const float z = (place.Z - region.Corner.Z) / grid.CellMetres;
			if (!(x >= 0.0f && x < static_cast<float>(grid.CellsX)) ||
				!(z >= 0.0f && z < static_cast<float>(grid.CellsZ)))
				return std::nullopt;
			const auto isWet = [&](int32_t cellX, int32_t cellZ) {
				if (cellX < 0 || cellZ < 0 || cellX >= grid.CellsX || cellZ >= grid.CellsZ) return false;
				const size_t cell = grid.Index(cellX, cellZ);
				return grid.Held[cell] <= SHALLOW_FREE && grid.Water[cell] >= SHOWN_WATER;
			};
			const auto surfaceOf = [&](int32_t cellX, int32_t cellZ) {
				const size_t cell = grid.Index(cellX, cellZ);
				return grid.Bed[cell] + grid.Water[cell] + grid.Raised[cell];
			};
			const auto atX = static_cast<int32_t>(x), atZ = static_cast<int32_t>(z);
			if (!isWet(atX, atZ)) return std::nullopt;

			const float lowX = std::floor(x - 0.5f), lowZ = std::floor(z - 0.5f);
			float height = 0.0f, total = 0.0f;
			Vector3 speed;
			for (int32_t corner = 0; corner < 4; corner++) {
				const int32_t cellX = static_cast<int32_t>(lowX) + (corner & 1);
				const int32_t cellZ = static_cast<int32_t>(lowZ) + (corner >> 1);
				if (!isWet(cellX, cellZ)) continue;
				const float weight = (1.0f - std::fabs(x - 0.5f - static_cast<float>(cellX))) *
									 (1.0f - std::fabs(z - 0.5f - static_cast<float>(cellZ)));
				height += surfaceOf(cellX, cellZ) * weight;
				speed = speed + region.SpeedIn(cellX, cellZ) * weight;
				total += weight;
			}
			WaterSample sample;
			sample.Body = water.Body;
			sample.Height = region.Corner.Y + height / total;
			sample.RestHeight = sample.Height;
			sample.WaveShare = 0.0f;
			sample.Depth = sample.Height - region.Corner.Y - grid.Bed[grid.Index(atX, atZ)];
			sample.Velocity = speed / total + water.Settings.Flow;
			sample.Density = water.Settings.Density;
			// Water that outruns its own waves is white, as in a river.
			const float froude = speed.Magnitude() / total / std::sqrt(9.81f * std::max(sample.Depth, 0.05f));
			sample.Rapids = Smooth((froude - 0.8f) / 1.2f);
			if (isWet(atX - 1, atZ) && isWet(atX + 1, atZ) && isWet(atX, atZ - 1) && isWet(atX, atZ + 1)) {
				const float slopeX = surfaceOf(atX + 1, atZ) - surfaceOf(atX - 1, atZ);
				const float slopeZ = surfaceOf(atX, atZ + 1) - surfaceOf(atX, atZ - 1);
				sample.Normal = Vector3{-slopeX, 2.0f * grid.CellMetres, -slopeZ}.Unit();
			}
			return sample;
		}

		bool Finite(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		std::vector<ChannelPoint> PointsOf(const ecs::Store &store, ecs::Entity body) {
			std::vector<ChannelPoint> points;
			store.EachChild(body, [&](ecs::Entity child) {
				const auto *shape = store.Get<scene::WaterPoint>(child);
				const auto *place = store.Get<scene::Transform>(child);
				if (shape == nullptr || place == nullptr || points.size() >= scene::MAX_WATER_POINTS) return;
				if (Finite(place->Frame.Position)) points.push_back({place->Frame.Position, *shape});
			});
			return points;
		}

		void BoundChannel(CompiledWater &water) {
			const float infinity = std::numeric_limits<float>::infinity();
			water.Bounds = {{infinity, infinity, infinity}, {-infinity, -infinity, -infinity}};
			for (const ChannelSection &section : water.Channel) {
				const Vector3 reach{section.HalfWidth, water.Waves.Reach, section.HalfWidth};
				const Vector3 low = section.Centre - reach - Vector3{0.0f, section.Depth, 0.0f};
				const Vector3 high = section.Centre + reach;
				water.Bounds.Minimum = {
					std::min(water.Bounds.Minimum.X, low.X),
					std::min(water.Bounds.Minimum.Y, low.Y),
					std::min(water.Bounds.Minimum.Z, low.Z)
				};
				water.Bounds.Maximum = {
					std::max(water.Bounds.Maximum.X, high.X),
					std::max(water.Bounds.Maximum.Y, high.Y),
					std::max(water.Bounds.Maximum.Z, high.Z)
				};
			}
		}

		void BoundCells(CompiledWater &water) {
			const WaterRegion &region = *water.Cells;
			const float width = static_cast<float>(region.Grid.CellsX) * region.Grid.CellMetres;
			const float length = static_cast<float>(region.Grid.CellsZ) * region.Grid.CellMetres;
			// A flood may stand over the tallest ground.
			float highest = -region.Floor;
			for (size_t cell = 0; cell < region.Grid.Water.size(); cell++)
				if (region.Grid.Water[cell] >= SHOWN_WATER)
					highest = std::max(
						highest, region.Grid.Bed[cell] + region.Grid.Water[cell] + region.Grid.Raised[cell]
					);
			water.AxisX = {1.0f, 0.0f, 0.0f};
			water.AxisZ = {0.0f, 0.0f, 1.0f};
			water.Bounds = {
				region.Corner - Vector3{0.0f, region.Floor, 0.0f},
				region.Corner + Vector3{width, highest, length}
			};
		}

		void BoundSurface(CompiledWater &water) {
			const scene::WaterBody &settings = water.Settings;
			float reachX = std::numeric_limits<float>::infinity(), reachZ = reachX;
			if (settings.Shape != scene::WaterShape::Ocean) {
				const Vector3 across = water.AxisX * (settings.Size.X * 0.5f);
				const Vector3 along = water.AxisZ * (settings.Size.Z * 0.5f);
				reachX = std::fabs(across.X) + std::fabs(along.X);
				reachZ = std::fabs(across.Z) + std::fabs(along.Z);
			}
			water.Bounds = {
				{water.Position.X - reachX, water.Position.Y - settings.Size.Y, water.Position.Z - reachZ},
				{water.Position.X + reachX, water.SurfaceY + water.Waves.Reach, water.Position.Z + reachZ}
			};
		}
	}

	float ShoreFadeAt(float edge, float fadeMetres) {
		return fadeMetres > 0.0f ? Smooth(edge / fadeMetres) : 1.0f;
	}

	float CompiledWater::SurfaceArea() const {
		switch (Settings.Shape) {
		case scene::WaterShape::Ocean:
		case scene::WaterShape::Simulated:
			return 0.0f;
		case scene::WaterShape::Rectangle:
			return Settings.Size.X * Settings.Size.Z;
		case scene::WaterShape::Ellipse:
			return Settings.Size.X * Settings.Size.Z * std::numbers::pi_v<float> * 0.25f;
		case scene::WaterShape::River:
			break;
		}
		float area = 0.0f;
		for (size_t index = 0; index + 1 < Channel.size(); index++)
			area += (Channel[index].HalfWidth + Channel[index + 1].HalfWidth) *
					(Channel[index + 1].Distance - Channel[index].Distance);
		return area;
	}

	float CompiledWater::Volume() const {
		if (Cells != nullptr) return static_cast<float>(Cells->Grid.Volume());
		if (Settings.Shape != scene::WaterShape::River)
			return SurfaceArea() * std::max(SurfaceY - Position.Y + Settings.Size.Y, 0.0f);
		// A parabolic bed holds two thirds of width by depth.
		float volume = 0.0f;
		for (size_t index = 0; index + 1 < Channel.size(); index++) {
			const ChannelSection &a = Channel[index], &b = Channel[index + 1];
			volume +=
				(a.HalfWidth * a.Depth + b.HalfWidth * b.Depth) * (2.0f / 3.0f) * (b.Distance - a.Distance);
		}
		return volume;
	}

	std::optional<float> CompiledWater::RestHeightAt(float x, float z) const {
		if (Cells != nullptr || x < Bounds.Minimum.X || x > Bounds.Maximum.X || z < Bounds.Minimum.Z ||
			z > Bounds.Maximum.Z)
			return std::nullopt;
		const auto rest = RestAt(*this, x, z);
		return rest ? std::optional(rest->SurfaceY) : std::nullopt;
	}

	std::optional<WaterSample> CompiledWater::At(const Vector3 &place) const {
		if (place.X < Bounds.Minimum.X || place.X > Bounds.Maximum.X || place.Z < Bounds.Minimum.Z ||
			place.Z > Bounds.Maximum.Z)
			return std::nullopt;
		if (Cells != nullptr) return InCells(*this, place);
		const auto rest = RestAt(*this, place.X, place.Z);
		if (!rest || !(rest->Depth > 0.0f)) return std::nullopt;

		// A wave moves points sideways, so find the rest point now over `place`.
		// Newton's method on two unknowns, with the slope of the sideways move.
		float restX = place.X, restZ = place.Z;
		WavePoint point;
		if (Waves.Count > 0) {
			for (int step = 0; step < INVERSE_STEPS; step++) {
				point = EvaluateWaves(Waves, restX, restZ, rest->Fade);
				const float missX = restX + point.Offset.X - place.X;
				const float missZ = restZ + point.Offset.Z - place.Z;
				if (std::fabs(missX) + std::fabs(missZ) < 1.0e-4f) break;
				float xx = 1.0f, xz = 0.0f, zz = 1.0f;
				for (int32_t index = 0; index < Waves.Count; index++) {
					const Wave &wave = Waves.Waves[index];
					const float angle =
						wave.WaveNumber * (wave.DirectionX * restX + wave.DirectionZ * restZ) + wave.Phase;
					const float squeeze =
						wave.Amplitude * rest->Fade * wave.Sharpness * wave.WaveNumber * std::cos(angle);
					xx -= squeeze * wave.DirectionX * wave.DirectionX;
					xz -= squeeze * wave.DirectionX * wave.DirectionZ;
					zz -= squeeze * wave.DirectionZ * wave.DirectionZ;
				}
				const float determinant = std::max(xx * zz - xz * xz, 0.05f);
				restX -= (zz * missX - xz * missZ) / determinant;
				restZ -= (xx * missZ - xz * missX) / determinant;
			}
			const float height = rest->SurfaceY + point.Offset.Y;
			point = EvaluateWaves(Waves, restX, restZ, rest->Fade, std::max(height - place.Y, 0.0f));
		}
		WaterSample sample;
		sample.Body = Body;
		sample.Height = rest->SurfaceY + point.Offset.Y;
		sample.RestHeight = rest->SurfaceY;
		sample.WaveShare = rest->Fade;
		sample.Depth = rest->Depth;
		sample.Normal = point.Normal;
		sample.Velocity = point.Velocity + rest->Current + Settings.Flow;
		sample.Density = Settings.Density;
		sample.Rapids = rest->Rapids;
		sample.Crowding = point.Crowding;
		return sample;
	}

	std::optional<WaterSample> WaterField::At(const Vector3 &place) const {
		std::optional<WaterSample> best;
		if (!Finite(place)) return best;
		for (const CompiledWater &water : Bodies) {
			auto sample = water.At(place);
			if (!sample) continue;
			// A place under this water's bed is not in it, though it may be in
			// another pool below. The bed moves with the surface at rest.
			if (place.Y < sample->Height - sample->Depth - water.Waves.Reach) continue;
			if (!best || sample->Height > best->Height) best = sample;
		}
		return best;
	}

	double WaterSeconds(const ecs::Store &store) {
		const ecs::WorldTime time = store.Time();
		const auto *authority = store.Resource<world::AuthorityTick>();
		const auto *clock = store.Resource<world::ServerClock>();
		if (store.AdoptOnly() && authority != nullptr && clock != nullptr && clock->TickDelta > 0.0) {
			// Between messages this machine's own clock carries the server's on.
			return static_cast<double>(authority->Tick) * clock->TickDelta +
				   (time.Elapsed - authority->LocalElapsed);
		}
		return static_cast<double>(time.Tick) * static_cast<double>(time.Delta);
	}

	std::vector<ChannelSection> BuildChannel(std::span<const ChannelPoint> points, float level) {
		std::vector<ChannelSection> sections;
		points = points.first(std::min(points.size(), static_cast<size_t>(scene::MAX_WATER_POINTS)));
		if (points.size() < 2) return sections;
		std::vector<Vector3> places;
		for (const ChannelPoint &point : points)
			places.push_back(point.Position);
		const char *failure = nullptr;
		const auto curve = core::Spline::Make(core::SplineKind::CatmullRom, places, false, failure);
		if (!curve) return sections;

		const size_t segments = points.size() - 1;
		// Fewer steps a segment on a river too long for the cap.
		const float step = std::max(
			CHANNEL_STEP_METRES, curve->Length() / static_cast<float>(MAX_CHANNEL_SECTIONS - segments - 1)
		);
		for (size_t segment = 0; segment < segments; segment++) {
			const ChannelPoint &a = points[segment], &b = points[segment + 1];
			const auto steps = static_cast<size_t>(std::max(std::ceil(curve->Lengths[segment] / step), 1.0f));
			const bool last = segment + 1 == segments;
			for (size_t index = 0; index < steps + (last ? 1 : 0); index++) {
				if (sections.size() >= MAX_CHANNEL_SECTIONS) break;
				const float share = static_cast<float>(index) / static_cast<float>(steps);
				ChannelSection section;
				section.Centre =
					curve->Position((static_cast<float>(segment) + share) / static_cast<float>(segments));
				// The curve may dip under a fall's foot and rise again. Water
				// does not, so height follows the points.
				section.Centre.Y = a.Position.Y + (b.Position.Y - a.Position.Y) * share + level;
				section.HalfWidth =
					std::max(a.Shape.Width + (b.Shape.Width - a.Shape.Width) * share, 0.1f) * 0.5f;
				section.Depth =
					std::max(a.Shape.Depth + (b.Shape.Depth - a.Shape.Depth) * share + level, 0.0f);
				section.Speed = a.Shape.Speed + (b.Shape.Speed - a.Shape.Speed) * share;
				if (!sections.empty())
					section.Distance =
						sections.back().Distance + (section.Centre - sections.back().Centre).Magnitude();
				sections.push_back(section);
			}
		}
		for (size_t index = 0; index < sections.size(); index++) {
			ChannelSection &section = sections[index];
			const Vector3 &before = sections[index == 0 ? 0 : index - 1].Centre;
			const Vector3 &after = sections[std::min(index + 1, sections.size() - 1)].Centre;
			const Vector3 run = after - before;
			const Vector3 level2{run.X, 0.0f, run.Z};
			const float flat = level2.Magnitude();
			// A plumb drop has no heading of its own and keeps the last one.
			const Vector3 heading =
				flat > 1.0e-4f ? level2 / flat
				: index > 0	   ? Vector3{sections[index - 1].Right.Z, 0.0f, -sections[index - 1].Right.X}
							   : Vector3{1.0f, 0.0f, 0.0f};
			section.Right = {-heading.Z, 0.0f, heading.X};
			section.Along = run.Magnitude() > 1.0e-4f ? run.Unit() : heading;
			const float slope = flat > 1.0e-4f ? std::max(-run.Y / flat, 0.0f) : FALL_SLOPE;
			// Past a Froude number of one, water outruns its own waves and breaks.
			const float froude = std::fabs(section.Speed) / std::sqrt(9.81f * std::max(section.Depth, 0.05f));
			section.Rapids = std::max(
				Smooth((slope - RAPID_SLOPE) / (FALL_SLOPE - RAPID_SLOPE)), Smooth((froude - 0.8f) / 1.2f)
			);
		}
		return sections;
	}

	std::optional<Vector3> WindOver(ecs::Store &store, const Vector3 &place) {
		const auto weather = WeatherOver(store, place + Vector3{0.0f, WIND_HEIGHT, 0.0f});
		return weather ? std::optional(weather->Wind) : std::nullopt;
	}

	WaterField CompileWater(ecs::Store &store, double seconds) {
		ENGINE_PROFILE_CAT("water.compile", core::ProfileCategory::Physics);
		WaterField field;
		field.Seconds = seconds;
		const world::WorldPoint origin = world::WorldPointOf(store, Vector3::Zero);

		std::vector<ecs::Entity> bodies;
		store.Query<const scene::WaterBody, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity entity, const scene::WaterBody &settings, const scene::Transform &placed) {
				if (settings.Enabled && Finite(settings.Size) && Finite(settings.Flow) &&
					std::isfinite(settings.Level) && std::isfinite(settings.Displaced) &&
					Finite(placed.Frame.Position))
					bodies.push_back(entity);
			}
		);
		std::ranges::sort(bodies, {}, &ecs::Entity::Id);

		for (const ecs::Entity entity : bodies) {
			CompiledWater water;
			water.Body = entity;
			water.Settings = *store.Get<scene::WaterBody>(entity);
			const core::CFrame frame = store.Get<scene::Transform>(entity)->Frame;
			water.Position = frame.Position;
			const Vector3 right = frame.RightVector();
			const float flat = std::sqrt(right.X * right.X + right.Z * right.Z);
			if (flat > 1.0e-4f) water.AxisX = {right.X / flat, 0.0f, right.Z / flat};
			water.AxisZ = {-water.AxisX.Z, 0.0f, water.AxisX.X};
			water.SurfaceY = water.Position.Y + water.Settings.Level + water.Settings.Displaced;

			if (water.Settings.Shape == scene::WaterShape::Simulated) {
				// Nothing is there until its ground is known.
				water.Cells = RegionOf(store, entity);
				if (water.Cells == nullptr) continue;
				BoundCells(water);
				field.Bodies.push_back(std::move(water));
				continue;
			}
			float depth = water.Settings.Size.Y + water.Settings.Level;
			if (water.Settings.Shape == scene::WaterShape::River) {
				water.Channel = BuildChannel(PointsOf(store, entity), water.Settings.Level);
				if (water.Channel.empty()) continue;
				depth = 0.0f;
				for (const ChannelSection &section : water.Channel)
					depth = std::max(depth, section.Depth);
			}
			if (!(depth > 0.0f)) continue;

			if (const auto *waves = store.Get<scene::WaterWaves>(entity)) {
				WaveConditions conditions;
				conditions.Depth = depth;
				conditions.Seconds = seconds;
				conditions.OriginX = origin.X;
				conditions.OriginZ = origin.Z;
				if (waves->Model == scene::WaterWaveModel::WindSea) {
					const Vector3 over{water.Position.X, water.SurfaceY, water.Position.Z};
					if (const auto wind = WindOver(store, over)) {
						conditions.Wind = *wind;
						conditions.HasWind = true;
					}
				}
				water.Waves = MakeWaves(*waves, conditions);
			}
			if (water.Channel.empty())
				BoundSurface(water);
			else
				BoundChannel(water);
			field.Bodies.push_back(std::move(water));
		}
		return field;
	}
}
