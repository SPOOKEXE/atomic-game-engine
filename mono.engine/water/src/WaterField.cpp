#include "WaterRegions.hpp"
#include "WaterWeather.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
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

		// The share of its width that water of the ground has at a place.
		float NarrowingAt(const CompiledWater &water, float x, float z) {
			if (!water.OfGround) return 1.0f;
			return static_cast<float>(scene::RiverNetwork::NarrowingAt(
				static_cast<double>(x) - water.RiversZero.X, static_cast<double>(z) - water.RiversZero.Z
			));
		}

		std::optional<RestWater> RestInChannel(const CompiledWater &water, float x, float z) {
			const auto river = water.Rivers->At(x - water.RiversZero.X, z - water.RiversZero.Z);
			if (!river) return std::nullopt;
			const float half = river->HalfWidth, side = river->Side / (half * NarrowingAt(water, x, z));
			// The bank stands in the rest of its width.
			if (std::fabs(side) > 1.0f) return std::nullopt;
			RestWater rest;
			rest.SurfaceY = water.RiversZero.Y + river->SurfaceY;
			// A rounded bed, deepest in the middle.
			rest.Depth = river->Depth * (1.0f - side * side);
			rest.Fade = ShoreFadeAt(half - std::fabs(river->Side), std::min(water.Settings.ShoreFade, half));
			// Slower along the banks than in the middle.
			rest.Current = river->Along * (river->Speed * (1.0f - 0.7f * side * side));
			rest.Rapids = river->Rapids;
			return rest;
		}

		std::optional<RestWater> RestAt(const CompiledWater &water, float x, float z) {
			if (water.Rivers != nullptr) return RestInChannel(water, x, z);
			RestWater rest;
			rest.SurfaceY = water.SurfaceY;
			rest.Depth = std::max(water.SurfaceY - water.Position.Y + water.Settings.Size.Y, 0.0f);
			if (water.Settings.Shape == scene::WaterShape::Ocean) return rest;
			const float edge = EdgeOf(water, x, z);
			if (edge < 0.0f) return std::nullopt;
			rest.Fade = ShoreFadeAt(edge, water.Settings.ShoreFade);
			if (water.OfGround) {
				// Its hollow is round, as `scene::RiverPond` says.
				const Vector3 offset{x - water.Position.X, 0.0f, z - water.Position.Z};
				const float narrow = NarrowingAt(water, x, z) * 0.5f;
				const float across = offset.Dot(water.AxisX) / (water.Settings.Size.X * narrow);
				const float along = offset.Dot(water.AxisZ) / (water.Settings.Size.Z * narrow);
				const float share = 1.0f - across * across - along * along;
				if (share < 0.0f) return std::nullopt;
				rest.Depth *= share;
			}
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

		using KeptRivers = decltype(WaterState::Rivers);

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

		// The channels of a river, kept from the last compile while its points and its
		// level stand. Null for one with nothing to draw a line through.
		//
		// @param kept Gets what is found, for the next compile.
		std::shared_ptr<const RiverChannels> RiversOf(
			const ecs::Store &store,
			ecs::Entity body,
			std::vector<ChannelPoint> points,
			float level,
			KeptRivers &kept
		) {
			std::shared_ptr<const RiverChannels> rivers;
			if (const WaterState *state = WaterStateOf(store)) {
				const auto last = std::ranges::find(state->Rivers, body, &KeptRivers::value_type::first);
				if (last != state->Rivers.end() && last->second->MadeFrom(points, level))
					rivers = last->second;
			}
			if (rivers == nullptr) {
				const RiverStretch whole{0, static_cast<uint32_t>(points.size())};
				rivers = std::make_shared<const RiverChannels>(points, std::span(&whole, 1), level);
				core::Metrics::Count("water.rivers_made", 1.0);
			}
			kept.emplace_back(body, rivers);
			return rivers->Pieces().empty() ? nullptr : rivers;
		}

		// The rivers and ponds of the ground, which a `Terrain` body fills.
		struct GroundWater {
			std::shared_ptr<const scene::RiverNetwork> Network;
			std::shared_ptr<const RiverChannels> Channels;
		};

		// Both null on ground without rivers, and before they are known.
		GroundWater GroundWaterOf(ecs::Store &store) {
			GroundWater water;
			if (!scene::HasSmoothTerrain(store)) return water;
			water.Network = scene::TerrainSnapshotOf(store, scene::TerrainWait::Never).Rivers;
			if (water.Network == nullptr) return water;
			WaterState *state = EnsureWaterState(store);
			if (state != nullptr && state->Ground == water.Network) {
				water.Channels = state->GroundRivers;
				return water;
			}
			std::vector<ChannelPoint> points;
			points.reserve(water.Network->Points().size());
			for (const scene::RiverPoint &point : water.Network->Points())
				points.push_back({{point.X, point.Y, point.Z}, {point.Width, point.Depth, point.Speed}});
			std::vector<RiverStretch> stretches;
			stretches.reserve(water.Network->Stretches().size());
			for (const scene::RiverStretch &stretch : water.Network->Stretches())
				stretches.push_back({stretch.First, stretch.Count});
			water.Channels = std::make_shared<const RiverChannels>(points, stretches, 0.0f);
			core::Metrics::Count("water.rivers_made", 1.0);
			if (state != nullptr) {
				state->Ground = water.Network;
				state->GroundRivers = water.Channels;
			}
			return water;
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

		// A pond of the ground as a body of the shape `Ellipse`.
		//
		// @param body The authored body, with its waves made.
		// @param zero Where the world's zero is from the origin.
		CompiledWater PondOf(const CompiledWater &body, const scene::RiverPond &pond, const Vector3 &zero) {
			CompiledWater water = body;
			water.Rivers = nullptr;
			water.Settings.Shape = scene::WaterShape::Ellipse;
			water.Settings.Size = {pond.HalfX * 2.0f, pond.Depth, pond.HalfZ * 2.0f};
			water.Position = zero + Vector3{pond.X, pond.Y, pond.Z};
			water.SurfaceY = water.Position.Y;
			water.AxisX = {pond.TurnX, 0.0f, pond.TurnZ};
			water.AxisZ = {-pond.TurnZ, 0.0f, pond.TurnX};
			BoundSurface(water);
			return water;
		}
	}

	namespace {
		// Runs `reach(a, b, metres)` between every two cross-sections that follow each other.
		template <typename Reach> void EachReach(const RiverChannels &rivers, const Reach &reach) {
			for (size_t piece = 0; piece < rivers.Pieces().size(); piece++) {
				const std::span<const ChannelSection> sections = rivers.SectionsOf(piece);
				for (size_t index = 0; index + 1 < sections.size(); index++)
					reach(
						sections[index],
						sections[index + 1],
						(sections[index + 1].Centre - sections[index].Centre).Magnitude()
					);
			}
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
		case scene::WaterShape::Terrain:
			break;
		}
		float area = 0.0f;
		EachReach(*Rivers, [&](const ChannelSection &a, const ChannelSection &b, float metres) {
			area += (a.HalfWidth + b.HalfWidth) * metres;
		});
		return area;
	}

	float CompiledWater::Volume() const {
		if (Cells != nullptr) return static_cast<float>(Cells->Grid.Volume());
		if (Settings.Shape != scene::WaterShape::River)
			// The round hollow of a pond of the ground holds half of what a box would.
			return SurfaceArea() * std::max(SurfaceY - Position.Y + Settings.Size.Y, 0.0f) *
				   (OfGround ? 0.5f : 1.0f);
		// A parabolic bed holds two thirds of width by depth.
		float volume = 0.0f;
		EachReach(*Rivers, [&](const ChannelSection &a, const ChannelSection &b, float metres) {
			volume += (a.HalfWidth * a.Depth + b.HalfWidth * b.Depth) * (2.0f / 3.0f) * metres;
		});
		return volume;
	}

	bool CompiledWater::Reaches(const core::AABB &box) const {
		if (!box.Overlaps(Bounds)) return false;
		return Rivers == nullptr ||
			   Rivers->Touches({box.Minimum - RiversZero, box.Maximum - RiversZero}, Waves.Reach);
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
			bool found = false;
			for (int step = 0; step < INVERSE_STEPS; step++) {
				point = EvaluateWaves(Waves, restX, restZ, rest->Fade);
				const float missX = restX + point.Offset.X - place.X;
				const float missZ = restZ + point.Offset.Z - place.Z;
				found = std::fabs(missX) + std::fabs(missZ) < 1.0e-4f;
				if (found) break;
				const float determinant =
					std::max(point.XAlongX * point.ZAlongZ - point.XAlongZ * point.XAlongZ, 0.05f);
				restX -= (point.ZAlongZ * missX - point.XAlongZ * missZ) / determinant;
				restZ -= (point.XAlongX * missZ - point.XAlongZ * missX) / determinant;
			}
			// Only the velocity under the surface is still to ask for.
			const float below = std::max(rest->SurfaceY + point.Offset.Y - place.Y, 0.0f);
			if (!found || below > 0.0f) point = EvaluateWaves(Waves, restX, restZ, rest->Fade, below);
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

	std::optional<Vector3> WindOver(ecs::Store &store, const Vector3 &place) {
		const auto weather = WeatherOver(store, place + Vector3{0.0f, WIND_HEIGHT, 0.0f});
		return weather ? std::optional(weather->Wind) : std::nullopt;
	}

	WaterField CompileWater(ecs::Store &store, double seconds) {
		ENGINE_PROFILE_CAT("water.compile", core::ProfileCategory::Physics);
		WaterField field;
		field.Seconds = seconds;
		const world::WorldPoint origin = world::WorldPointOf(store, Vector3::Zero);
		const Vector3 zero{
			static_cast<float>(-origin.X), static_cast<float>(-origin.Y), static_cast<float>(-origin.Z)
		};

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

		KeptRivers kept;
		bool fillsGround = false;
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
			std::shared_ptr<const scene::RiverNetwork> network;
			if (water.Settings.Shape == scene::WaterShape::Terrain) {
				GroundWater ground = GroundWaterOf(store);
				fillsGround |= ground.Channels != nullptr;
				if (ground.Channels == nullptr || ground.Channels->Pieces().empty()) continue;
				network = std::move(ground.Network);
				water.Rivers = std::move(ground.Channels);
				water.RiversZero = zero;
				water.OfGround = true;
				water.Settings.Shape = scene::WaterShape::River;
				water.Settings.Level = water.Settings.Displaced = 0.0f;
				depth = water.Rivers->Deepest();
			} else if (water.Settings.Shape == scene::WaterShape::River) {
				std::vector<ChannelPoint> points = PointsOf(store, entity);
				if (points.empty()) continue;
				// In whole metres, so that the same river is found again after the
				// world's zero has moved.
				const Vector3 &first = points.front().Position;
				water.RiversZero = {std::floor(first.X), std::floor(first.Y), std::floor(first.Z)};
				for (ChannelPoint &point : points)
					point.Position = point.Position - water.RiversZero;
				water.Rivers = RiversOf(store, entity, std::move(points), water.Settings.Level, kept);
				if (water.Rivers == nullptr) continue;
				depth = water.Rivers->Deepest();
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
			if (water.Rivers == nullptr) {
				BoundSurface(water);
			} else {
				// A wave leans over the bank by no more than it rises.
				const float over = water.Waves.Reach;
				const core::AABB &all = water.Rivers->Bounds();
				water.Bounds = {
					all.Minimum + water.RiversZero - Vector3{over, over, over},
					all.Maximum + water.RiversZero + Vector3{over, over, over}
				};
			}
			if (network != nullptr)
				for (const scene::RiverPond &pond : network->Ponds())
					field.Bodies.push_back(PondOf(water, pond, zero));
			field.Bodies.push_back(std::move(water));
		}
		// Only a world that has rivers, or had some, is given a place to keep them.
		const WaterState *state = WaterStateOf(store);
		if (!kept.empty() || (state != nullptr && !state->Rivers.empty()))
			if (WaterState *held = EnsureWaterState(store)) held->Rivers = std::move(kept);
		if (state != nullptr && state->Ground != nullptr && !fillsGround)
			if (WaterState *held = EnsureWaterState(store)) {
				held->Ground = nullptr;
				held->GroundRivers = nullptr;
			}
		return field;
	}
}
