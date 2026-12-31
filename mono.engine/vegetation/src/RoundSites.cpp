#include "RoundSites.hpp"

#include "Seeds.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		// Heights a chunk is read at along a side: every eight metres for what is as wide as a bush,
		// and each metre for what lies on the ground.
		constexpr int64_t WIDE_STEPS = 2;
		constexpr int64_t CLOSE_STEPS = 16;
		// Metres of detail left out of the wide ones, which no tree is chosen by.
		constexpr double WIDE_DETAIL = 2.0;
		// Chunks on a side of a square whose corners know the climate, as a shift.
		constexpr int CLIMATE_SHIFT = 1;
		// Metres to the ground a place is compared with for whether it lies in a gully, and the
		// rise on every side that makes it a deep one.
		constexpr double GULLY = 32.0;
		constexpr double DEEP = 0.25;
		// Where no water is: so far under the ground that nothing hears of it.
		constexpr double DRY = 400.0;
		// Metres over still water from which on a site counts. What roots in shallow water has a
		// `WaterDistance` for it, and everything else begins above the waves.
		constexpr float WET = -1.4f;
		// Degrees that a metre over the sea takes, as in `scene::PlanetGround::EvenTemperatureAt`.
		constexpr double COLDER = 0.0065;
		// Steeper than this no trunk roots.
		constexpr float CLIFF = 0.5f;
		// Metres that the ground may be off from the generated one before it counts as dug or
		// heaped up, and that a tree and a tuft need free above them.
		constexpr float MOVED = 0.35f;
		constexpr std::array<double, 2> ROOM{1.0, 7.0};
		// The narrowest a metre across the squares gets, where they lean most.
		constexpr double NARROWEST = 0.7;

		PlanetPlace Unit(const PlanetPlace &place) {
			const double by =
				1.0 / std::sqrt(place[0] * place[0] + place[1] * place[1] + place[2] * place[2]);
			return {place[0] * by, place[1] * by, place[2] * by};
		}
		Vector3 Near(const PlanetPlace &place) {
			return {static_cast<float>(place[0]), static_cast<float>(place[1]), static_cast<float>(place[2])};
		}
		PlanetPlace Cross(const PlanetPlace &a, const PlanetPlace &b) {
			return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
		}
		// Two ways along the ground, square to each other and to `way`.
		std::array<PlanetPlace, 2> Level(const PlanetPlace &way) {
			const size_t least = std::abs(way[0]) < 0.6 ? 0 : 1;
			PlanetPlace axis{};
			axis[least] = 1.0;
			const PlanetPlace right = Unit(Cross(axis, way));
			return {right, Cross(way, right)};
		}
		PlanetPlace Step(const PlanetPlace &way, const PlanetPlace &along, double metres, double radius) {
			PlanetPlace out = way;
			for (size_t axis = 0; axis < 3; ++axis)
				out[axis] += along[axis] * (metres / radius);
			return Unit(out);
		}
		double Even(const std::array<double, 4> &c, double u, double v) {
			return (c[0] * (1.0 - u) + c[1] * u) * (1.0 - v) + (c[2] * (1.0 - u) + c[3] * u) * v;
		}
	}

	// One chunk while its sites are gathered.
	struct RoundSoil::Square {
		ChunkKey Key;
		int64_t Steps = 1;
		const scene::RoundGround::Body *Body = nullptr;
		// The feet of its corners, along its columns first.
		std::array<PlanetPlace, 4> Feet{};
		std::array<const Corner *, 4> Climate{};
		// The heights that were asked for. The others are no numbers.
		std::vector<double> Heights;
		// Whether a river may run through it.
		bool Watered = false;
	};

	RoundSoil::RoundSoil(
		const GeneratedGround &ground, const RoundCells &cells, const world::WorldPoint &zero, bool coarse
	)
		: Made(ground), Cells(cells), Zero(zero), Coarse(coarse),
		  Edited(ground.Smooth->Volume != nullptr && !ground.Smooth->Volume->Empty()) {}

	double RoundSoil::HeightIn(ChunkKey key, int64_t steps, int64_t across, int64_t down) {
		const int64_t x = key.X * steps + across, z = key.Z * steps + down;
		const bool close = steps == CLOSE_STEPS;
		const uint64_t name =
			(static_cast<uint64_t>(x) << 32 | static_cast<uint64_t>(z)) << 1 | (close ? 1 : 0);
		const auto [held, added] = Heights.try_emplace(Combine(static_cast<uint64_t>(key.Face), name), 0.0);
		if (added) {
			const PlanetPlace way = WayTo(key, steps, x, z);
			const scene::PlanetGround &land = *Cells.BodyOf(key).Land;
			held->second = close ? land.HeightAt(way) : land.HeightAt(way, WIDE_DETAIL);
		}
		return held->second;
	}

	PlanetPlace RoundSoil::WayTo(ChunkKey key, int64_t steps, int64_t x, int64_t z) {
		// By the finest steps there are, so that the lattices share their lines.
		const int64_t by = CLOSE_STEPS / steps;
		const auto tangent = [&](int64_t line) {
			const auto [held, added] = Lines.try_emplace(line * by, 0.0);
			if (added)
				held->second = scene::PlanetTangentAt(
					static_cast<double>(line * by) / static_cast<double>(Cells.Side(key) * CLOSE_STEPS)
				);
			return held->second;
		};
		const double across = tangent(x);
		return scene::PlanetWayBetween(
			static_cast<uint32_t>(key.Face) % scene::PLANET_FACES, across, tangent(z)
		);
	}

	RoundSoil::Corner RoundSoil::WorkCorner(ChunkKey key, int64_t across, int64_t down) const {
		const scene::RoundGround::Body &body = Cells.BodyOf(key);
		const scene::PlanetGround &land = *body.Land;
		const PlanetPlace way = Cells.WayIn(
			vegetation::Within(key, CLIMATE_SHIFT),
			CLIMATE_SHIFT,
			static_cast<double>(across),
			static_cast<double>(down)
		);
		const std::array<PlanetPlace, 2> level = Level(way);
		const std::array<PlanetPlace, 5> ways{
			way,
			Step(way, level[0], -GULLY, body.Radius),
			Step(way, level[0], GULLY, body.Radius),
			Step(way, level[1], -GULLY, body.Radius),
			Step(way, level[1], GULLY, body.Radius)
		};
		std::array<double, ways.size()> heights{};
		land.HeightsAt(ways, GULLY * 0.25, heights);
		const double height = heights[0];
		const scene::PlanetSite site = scene::PlanetSiteAt(land, way, height);
		Corner corner;
		// As at the level of the sea: a site has a height of its own.
		corner.Temperature =
			site.Climate.Temperature + std::max(height - double(land.Planet().SeaLevel), 0.0) * COLDER;
		corner.Moisture = site.Climate.Moisture;
		corner.Rock = site.Climate.Rock;
		corner.Water = height - std::min<double>(site.OverWater, DRY);
		corner.Shore = height - std::min<double>(site.FromWater, DRY);
		double around = 0.0;
		for (size_t beside = 1; beside < heights.size(); ++beside)
			around += heights[beside] * 0.25;
		corner.Hollow = std::clamp((around - height) / (GULLY * DEEP), -1.0, 1.0);
		return corner;
	}

	const RoundSoil::Corner &RoundSoil::CornerAt(ChunkKey key, int64_t across, int64_t down) {
		const ChunkKey wide = vegetation::Within(key, CLIMATE_SHIFT);
		const uint64_t name =
			static_cast<uint64_t>(wide.X + across) << 32 | static_cast<uint64_t>(wide.Z + down);
		const auto [held, added] = Corners.try_emplace(Combine(static_cast<uint64_t>(key.Face), name));
		if (added) held->second = WorkCorner(key, across, down);
		return held->second;
	}

	RoundSoil::Square RoundSoil::SquareOf(ChunkKey key, int64_t steps) {
		Square square;
		square.Key = key;
		square.Steps = steps;
		square.Body = &Cells.BodyOf(key);
		for (size_t corner = 0; corner < 4; ++corner) {
			const auto across = static_cast<int64_t>(corner & 1), down = static_cast<int64_t>(corner >> 1);
			square.Feet[corner] = WayTo(key, 1, key.X + across, key.Z + down);
			for (double &axis : square.Feet[corner])
				axis *= square.Body->Radius;
			square.Climate[corner] = &CornerAt(key, across, down);
		}
		PlanetPlace middle{};
		for (size_t axis = 0; axis < 3; ++axis)
			middle[axis] = square.Feet[0][axis] + square.Feet[3][axis];
		// Its sides need not be square, so a little more than half the way between two corners.
		const double reach = 0.75 * std::sqrt(SquaredBetween(square.Feet[0], square.Feet[3]));
		scene::PlanetRiver river;
		square.Watered = square.Body->Land->RiverAt(Unit(middle), reach, river);
		square.Heights.assign(
			static_cast<size_t>((steps + 1) * (steps + 1)), std::numeric_limits<double>::quiet_NaN()
		);
		return square;
	}

	// Works out all of a site but its key, at a place in its chunk from 0 to 1. Its foot is there.
	void RoundSoil::Fill(Square &square, double across, double down, RoundSite &site) {
		const int64_t steps = square.Steps;
		const double x = across * static_cast<double>(steps), z = down * static_cast<double>(steps);
		const int64_t column = std::clamp<int64_t>(static_cast<int64_t>(x), 0, steps - 1),
					  row = std::clamp<int64_t>(static_cast<int64_t>(z), 0, steps - 1);
		std::array<double, 4> heights{};
		for (size_t corner = 0; corner < 4; ++corner) {
			const int64_t atX = column + static_cast<int64_t>(corner & 1),
						  atZ = row + static_cast<int64_t>(corner >> 1);
			double &held = square.Heights[static_cast<size_t>(atZ * (steps + 1) + atX)];
			if (std::isnan(held)) held = HeightIn(square.Key, steps, atX, atZ);
			heights[corner] = held;
		}
		const double u = x - static_cast<double>(column), v = z - static_cast<double>(row);
		const double height = Even(heights, u, v);
		const PlanetPlace way = Unit(site.Foot);
		site.Altitude = static_cast<float>(height);
		site.Up = Near(way);
		// The two sides of the chunk with the ground's rise along them. They need not be square.
		const double by = 1.0 / static_cast<double>(steps);
		const double rises[2]{
			(heights[1] - heights[0]) * (1.0 - v) + (heights[3] - heights[2]) * v,
			(heights[2] - heights[0]) * (1.0 - u) + (heights[3] - heights[1]) * u
		};
		std::array<PlanetPlace, 2> sides{};
		for (size_t axis = 0; axis < 3; ++axis) {
			sides[0][axis] = (square.Feet[1][axis] - square.Feet[0][axis]) * by + way[axis] * rises[0];
			sides[1][axis] = (square.Feet[2][axis] - square.Feet[0][axis]) * by + way[axis] * rises[1];
		}
		const Vector3 normal = Near(Unit(Cross(sides[0], sides[1])));
		site.Normal = normal.Dot(site.Up) < 0.0f ? normal * -1.0f : normal;

		const double inX = (static_cast<double>(square.Key.X & 1) + across) * 0.5,
					 inZ = (static_cast<double>(square.Key.Z & 1) + down) * 0.5;
		const auto even = [&](double Corner::*of) {
			std::array<double, 4> corners{};
			for (size_t corner = 0; corner < 4; ++corner)
				corners[corner] = square.Climate[corner]->*of;
			return Even(corners, inX, inZ);
		};
		const double sea = square.Body->Land->Planet().SeaLevel;
		site.Climate.Temperature =
			static_cast<float>(even(&Corner::Temperature) - std::max(height - sea, 0.0) * COLDER);
		site.Climate.Moisture = static_cast<float>(even(&Corner::Moisture));
		site.Climate.Rock = static_cast<float>(even(&Corner::Rock));
		site.OverWater = static_cast<float>(height - even(&Corner::Water));
		site.FromWater = static_cast<float>(height - even(&Corner::Shore));
		// The corners are too far apart for a river. Its banks are land like any other, and in its bed
		// nothing takes root: `Spread` leaves out what is so deep.
		if (scene::PlanetRiver river;
			square.Watered && square.Body->Land->RiverAt(way, 0.0, river) && river.Away < 0.0)
			site.OverWater = static_cast<float>(-DRY);
		site.Hollow = static_cast<float>(even(&Corner::Hollow));
	}

	void RoundSoil::Spread(
		ChunkKey key,
		ChunkKey area,
		int shift,
		size_t stratum,
		double margin,
		uint64_t seed,
		std::vector<RoundSite> &out
	) {
		Square square =
			SquareOf(key, stratum == static_cast<size_t>(Stratum::Ground) ? CLOSE_STEPS : WIDE_STEPS);
		const double extent = Cells.Extent(key, 0);
		const auto cells = static_cast<int64_t>(std::lround(extent / Spacings[stratum]));
		const double cell = 1.0 / static_cast<double>(cells);
		// A square off the middle of its face covers less ground, so it keeps fewer of its sites.
		const auto side = static_cast<double>(Cells.Side(key));
		const auto share = static_cast<float>(scene::PlanetAreaAt(
			{static_cast<uint32_t>(key.Face) % scene::PLANET_FACES,
			 (static_cast<double>(key.X) + 0.5) / side,
			 (static_cast<double>(key.Z) + 0.5) / side}
		));
		// What of the chunk lies near enough, in chunks from its corner.
		const bool same = key.Face == area.Face;
		const double beyond = margin / (extent * NARROWEST);
		const double wide = static_cast<double>(int64_t{1} << shift);
		const double lowX = static_cast<double>((area.X << shift) - key.X),
					 lowZ = static_cast<double>((area.Z << shift) - key.Z);
		const bool inside = same && vegetation::Within(key, shift) == area;
		const PlanetPlace centre = Cells.MiddleOf(area, shift);
		const double reach = Cells.HalfDiagonal(area, shift) + margin;
		const uint64_t own = Combine(
			Combine(seed, static_cast<uint64_t>(key.Face)),
			static_cast<uint64_t>(key.X) << 32 | static_cast<uint64_t>(key.Z)
		);
		for (int64_t row = 0; row < cells; ++row)
			for (int64_t column = 0; column < cells; ++column) {
				RoundSite site;
				site.Key = Combine(own, static_cast<uint64_t>(row * cells + column));
				Stream random(site.Key);
				// One site in each cell, kept off its edges so two seldom touch.
				const double u =
					(static_cast<double>(column) + 0.12 + 0.76 * static_cast<double>(random.Unit())) * cell;
				const double v =
					(static_cast<double>(row) + 0.12 + 0.76 * static_cast<double>(random.Unit())) * cell;
				if (random.Unit() >= share) continue;
				if (same && !inside &&
					(u < lowX - beyond || u > lowX + wide + beyond || v < lowZ - beyond ||
					 v > lowZ + wide + beyond))
					continue;
				for (size_t axis = 0; axis < 3; ++axis)
					site.Foot[axis] = Even(
						{square.Feet[0][axis],
						 square.Feet[1][axis],
						 square.Feet[2][axis],
						 square.Feet[3][axis]},
						u,
						v
					);
				if (!same && SquaredBetween(site.Foot, centre) > reach * reach) continue;
				site.Inside = inside;
				Fill(square, u, v, site);
				if (site.OverWater >= WET) out.push_back(site);
			}
	}

	void RoundSoil::Enter(ChunkKey key) {
		// Its lines are at other tangents.
		if (std::exchange(Body, &Cells.BodyOf(key)) != &Cells.BodyOf(key)) Lines.clear();
	}

	void RoundSoil::GatherChunk(
		ChunkKey key, size_t stratum, const StratumDemand &demand, uint64_t seed, std::vector<RoundSite> &out
	) {
		if (demand.Spacing <= 0.0f) return;
		Enter(key);
		Spacings[stratum] = SpacingIn(key, demand);
		Spread(key, key, 0, stratum, 0.0, Combine(seed, stratum), out);
	}

	double RoundSoil::SpacingIn(ChunkKey key, const StratumDemand &demand) const {
		// A whole number of sites on each side of a chunk.
		const double extent = Cells.Extent(key, 0);
		return extent / std::max(std::ceil(extent / static_cast<double>(demand.Spacing)), 1.0);
	}

	GatheredRoundSites RoundSoil::Gather(
		ChunkKey key,
		int shift,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		uint64_t seed,
		bool ground
	) {
		ENGINE_PROFILE_CAT("vegetation.sites-round", core::ProfileCategory::Terrain);
		GatheredRoundSites sites;
		const PlanetPlace middle = Cells.MiddleOf(key, shift);
		Enter(key);
		const int32_t body = key.Face / static_cast<int32_t>(scene::PLANET_FACES);
		std::vector<ChunkKey> chunks;
		for (size_t stratum = 0; stratum < STRATUM_COUNT; ++stratum) {
			const StratumDemand &demand = demands[stratum];
			if (demand.Spacing <= 0.0f || (stratum == static_cast<size_t>(Stratum::Ground) && !ground))
				continue;
			Spacings[stratum] = SpacingIn(key, demand);
			chunks.clear();
			Cells.Within(body, middle, Cells.HalfDiagonal(key, shift) + demand.Margin, 0, chunks);
			for (const ChunkKey &chunk : chunks)
				Spread(chunk, key, shift, stratum, demand.Margin, Combine(seed, stratum), sites[stratum]);
		}
		return sites;
	}

	std::array<int32_t, 3> RoundSoil::CornerNear(const PlanetPlace &place) const {
		std::array<int32_t, 3> corner{};
		for (size_t axis = 0; axis < 3; ++axis)
			corner[axis] = static_cast<int32_t>(std::floor(place[axis] / Made.Smooth->VoxelSize + 0.5));
		return corner;
	}

	bool RoundSoil::Settle(const RoundSite &site, bool woody, Vector3 &at, Vector3 &normal) {
		const PlanetPlace way = Unit(site.Foot);
		const scene::RoundGround::Body &body = *Body;
		double height = site.Altitude;
		normal = site.Normal;
		if (!Coarse && woody) {
			height = body.Land->HeightAt(way);
			const std::array<PlanetPlace, 2> level = Level(way);
			Vector3 out = Near(way);
			for (const PlanetPlace &along : level)
				out = out - Near(along) * static_cast<float>(
											  body.Land->HeightAt(Step(way, along, 1.0, body.Radius)) - height
										  );
			normal = out.Unit();
			if (normal.Dot(site.Up) < CLIFF) return false;
		}
		const auto over = [&](double metres) {
			PlanetPlace place{};
			for (size_t axis = 0; axis < 3; ++axis)
				place[axis] = body.Middle[axis] + way[axis] * (body.Radius + height + metres);
			return place;
		};
		const PlanetPlace foot = over(0.0);
		at = {
			static_cast<float>(foot[0] - Zero.X),
			static_cast<float>(foot[1] - Zero.Y),
			static_cast<float>(foot[2] - Zero.Z)
		};
		if (!Edited) return true;
		const double room = ROOM[woody ? 1 : 0];
		std::array<int32_t, 3> low = CornerNear(foot), high = low;
		const std::array<int32_t, 3> top = CornerNear(over(room));
		for (size_t axis = 0; axis < 3; ++axis) {
			low[axis] = std::min(low[axis], top[axis]) - 2;
			high[axis] = std::max(high[axis], top[axis]) + 2;
		}
		if (!Made.Smooth->Volume->Touches(low, high)) return true;
		const scene::TerrainField field = Made.Smooth->Field();
		if (std::abs(scene::TerrainDistanceAt(field, foot)) > MOVED) return false;
		for (double metres = 1.0; metres <= room; metres += 1.0)
			if (scene::TerrainDistanceAt(field, over(metres)) <= 0.0f) return false;
		const std::array<int32_t, 3> under = CornerNear(over(-0.5 * Made.Smooth->VoxelSize));
		return field.MaterialAt(under[0], under[1], under[2]) == scene::TERRAIN_NATURAL;
	}

	RoundSite RoundSoil::SiteAt(int32_t body, const PlanetPlace &way) {
		const scene::PlanetFacePlace place = scene::PlanetFaceAt(way);
		ChunkKey key{
			0, 0, body * static_cast<int32_t>(scene::PLANET_FACES) + static_cast<int32_t>(place.Face)
		};
		const int64_t side = Cells.Side(key);
		const double across = place.Across * static_cast<double>(side),
					 down = place.Down * static_cast<double>(side);
		key.X = std::min(static_cast<int64_t>(across), side - 1);
		key.Z = std::min(static_cast<int64_t>(down), side - 1);
		Enter(key);
		Square square = SquareOf(key, WIDE_STEPS);
		RoundSite site;
		for (size_t axis = 0; axis < 3; ++axis)
			site.Foot[axis] = way[axis] * square.Body->Radius;
		Fill(square, across - static_cast<double>(key.X), down - static_cast<double>(key.Z), site);
		return site;
	}

	uint64_t RoundSoil::EditsIn(ChunkKey key, int shift) const {
		if (!Edited) return 0;
		const scene::RoundGround::Body &body = Cells.BodyOf(key);
		const PlanetPlace way = Unit(Cells.MiddleOf(key, shift));
		const double height = body.Land->HeightAt(way);
		// The ground of a square is no higher or lower than this from its middle, but for cliffs.
		const double half = Cells.HalfDiagonal(key, shift), wide = half * 2.0 + ROOM[1];
		std::array<int32_t, 3> low{}, high{};
		for (size_t axis = 0; axis < 3; ++axis) {
			const double at = body.Middle[axis] + way[axis] * (body.Radius + height);
			low[axis] = static_cast<int32_t>(std::floor((at - wide) / Made.Smooth->VoxelSize));
			high[axis] = static_cast<int32_t>(std::ceil((at + wide) / Made.Smooth->VoxelSize));
		}
		return Made.Smooth->Volume->SignatureInBox(low, high);
	}
}
