// The map of a round body in memory: where its cells lie, and what is between them.
//
// Every machine must come to the same bits, so this file uses `+ - * /`, `floor` and the
// square root alone. `CMakeLists.txt` keeps the compiler from fusing its products.

#include "Eight.hpp"
#include "PlanetGrid.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace engine::scene {
	namespace {
		using namespace detail;

		bool Fits(const PlanetMapAbout &about) {
			const auto within = [](float value, float least, float most) {
				// None is not within.
				return value >= least && value <= most;
			};
			return about.Side >= PLANET_MAP_SIDE[0] && about.Side <= PLANET_MAP_SIDE[1] &&
				   std::has_single_bit(about.Side) && about.Plates <= PLANET_PLATES[1] &&
				   within(about.Radius, PLANET_RADIUS[0], PLANET_RADIUS[1]) &&
				   within(about.SeaLevel, PLANET_SEA[0], PLANET_SEA[1]) &&
				   within(about.Temperature, PLANET_TEMPERATURE[0], PLANET_TEMPERATURE[1]) &&
				   within(about.LandShare, 0.0f, 1.0f) && within(about.Age, PLANET_AGE[0], PLANET_AGE[1]) &&
				   within(about.Lowest, -about.Radius * PLANET_RELIEF_SHARE, about.Highest) &&
				   within(about.Highest, about.Lowest, about.Radius * PLANET_RELIEF_SHARE) &&
				   about.Highest > about.Lowest;
		}

		uint64_t Stir(uint64_t key, uint64_t value) {
			key = (key ^ value) * 0x9e3779b97f4a7c15ull;
			return key ^ (key >> 32);
		}
	}

	std::shared_ptr<const PlanetMap>
	PlanetMap::Make(const PlanetMapAbout &about, std::vector<PlanetCell> cells) {
		if (!Fits(about) || cells.size() != size_t(FACES) * about.Side * about.Side) return nullptr;
		for (const PlanetCell &cell : cells)
			if ((cell.Way & 15) > PlanetCell::NOWHERE) return nullptr;
		return std::make_shared<const PlanetMap>(Token{}, about, std::move(cells));
	}

	PlanetMap::PlanetMap(Token, const PlanetMapAbout &about, std::vector<PlanetCell> cells)
		: Numbers(about), Held(std::move(cells)), Tangents(ColumnTangents(about.Side)),
		  Step((double(about.Highest) - double(about.Lowest)) / 65535.0) {
		uint64_t key = Stir(Stir(0x7061, about.Side), uint64_t(about.Seed) << 32 | about.Plates);
		for (const float value :
			 {about.Radius,
			  about.SeaLevel,
			  about.Temperature,
			  about.LandShare,
			  about.Age,
			  about.HasSea ? 1.0f : 0.0f,
			  about.Lowest,
			  about.Highest})
			key = Stir(key, std::bit_cast<uint32_t>(value == 0.0f ? 0.0f : value));
		for (const PlanetCell &cell : Held)
			key = Stir(
				key,
				uint64_t(cell.Height) | uint64_t(cell.Water) << 16 | uint64_t(cell.Moisture) << 32 |
					uint64_t(cell.Flow) << 40 | uint64_t(cell.Way) << 48 | uint64_t(cell.Fold) << 56
			);
		Key = key == 0 ? 1 : key;

		// As far as `Gather` looks at the corner of a face, and two cells more.
		constexpr int NEAR = 6;
		Lakes.resize((Held.size() + 63) / 64);
		std::vector<uint32_t> last, next;
		const auto mark = [&](uint32_t cell) {
			uint64_t &word = Lakes[cell / 64];
			const uint64_t bit = uint64_t(1) << (cell % 64);
			if ((word & bit) == 0) word |= bit, next.push_back(cell);
		};
		for (uint32_t cell = 0; cell < Held.size(); ++cell)
			if (Held[cell].IsLake()) mark(cell);
		for (int step = 0; step < NEAR; ++step) {
			last.swap(next), next.clear();
			for (const uint32_t cell : last)
				for (uint32_t way = 0; way < 8; ++way)
					if (const uint32_t beside = Beside(about.Side, cell, way); beside != NO_CELL)
						mark(beside);
		}
	}

	const char *PlanetMap::FaceName(uint32_t face) {
		constexpr std::array<const char *, FACES> NAMES{"+X", "-X", "+Y", "-Y", "+Z", "-Z"};
		return face < FACES ? NAMES[face] : "";
	}

	PlanetPlace PlanetMap::WayOf(uint32_t cell) const {
		const uint32_t side = Numbers.Side, face = cell / (side * side), in = cell % (side * side);
		const FaceAxes &axes = FACE_AXES[face];
		const double right = Tangents[in % side], down = Tangents[in / side];
		PlanetPlace way;
		for (size_t axis = 0; axis < 3; ++axis)
			way[axis] = axes.Out[axis] + axes.Right[axis] * right + axes.Down[axis] * down;
		return Unit(way);
	}

	uint32_t PlanetMap::CellAt(const PlanetPlace &way) const {
		const uint32_t side = Numbers.Side, face = FaceOf(way);
		const FaceAxes &axes = FACE_AXES[face];
		const double out = Dot(axes.Out, way);
		const auto place = [&](const std::array<int32_t, 3> &axis) {
			const double at = (AngleOf(Dot(axis, way) / out) * (2.0 / std::numbers::pi) + 0.5) * side;
			return uint32_t(std::clamp(std::floor(at), 0.0, side - 1.0));
		};
		return (face * side + place(axes.Down)) * side + place(axes.Right);
	}

	uint32_t PlanetMap::Beside(uint32_t side, uint32_t cell, uint32_t way) {
		constexpr std::array<std::array<int32_t, 2>, 8> WAYS{
			{{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}}
		};
		const uint32_t face = cell / (side * side), in = cell % (side * side);
		const auto wide = int32_t(side);
		int32_t x = int32_t(in % side) + WAYS[way][0], y = int32_t(in / side) + WAYS[way][1];
		const bool offX = x < 0 || x >= wide, offY = y < 0 || y >= wide;
		if (!offX && !offY) return (face * side + uint32_t(y)) * side + uint32_t(x);
		if (offX && offY) return NO_CELL;
		// Over an edge: the outermost cell of the face there, at the same place along the edge.
		// In half cells from the middle of the cube.
		const FaceAxes &axes = FACE_AXES[face];
		const int32_t right = offX ? (x < 0 ? -wide : wide) : 2 * x + 1 - wide;
		const int32_t down = offY ? (y < 0 ? -wide : wide) : 2 * y + 1 - wide;
		std::array<int32_t, 3> at{};
		for (size_t axis = 0; axis < 3; ++axis)
			at[axis] = axes.Out[axis] * (wide - 1) + axes.Right[axis] * right + axes.Down[axis] * down;
		uint32_t to = 0;
		for (size_t axis = 0; axis < 3; ++axis)
			if (at[axis] == wide || at[axis] == -wide) to = uint32_t(axis) * 2 + (at[axis] < 0 ? 1u : 0u);
		const auto place = [&](const std::array<int32_t, 3> &axis) {
			return uint32_t(axis[0] * at[0] + axis[1] * at[1] + axis[2] * at[2] + wide - 1) / 2;
		};
		return (to * side + place(FACE_AXES[to].Down)) * side + place(FACE_AXES[to].Right);
	}

	namespace {
		// The eighths of a doubling.
		constexpr std::array<double, 8> EIGHTHS{
			1.0,
			1.0905077326652577,
			1.189207115002721,
			1.2968395546510096,
			1.4142135623730951,
			1.5422108254079407,
			1.681792830507429,
			1.8340080864093424
		};
	}

	double PlanetMap::FlowOf(uint8_t flow) {
		if (flow == 0) return 0.0;
		const uint32_t steps = flow - 1u;
		return 0.01 * EIGHTHS[steps % 8] * double(uint64_t(1) << (steps / 8));
	}

	uint8_t PlanetMap::FlowCode(double cubicMetresASecond) {
		// The largest step that is not over it.
		uint32_t low = 0, high = 255;
		while (low < high) {
			const uint32_t middle = (low + high + 1) / 2;
			if (FlowOf(uint8_t(middle)) <= cubicMetresASecond)
				low = middle;
			else
				high = middle - 1;
		}
		return uint8_t(low);
	}

	template <PlanetMap::Asked For>
	ENGINE_EIGHT_INLINE PlanetMapPlace PlanetMap::Gather(const PlanetPlace &way) const {
		constexpr bool All = For == Asked::All;
		const auto side = int32_t(Numbers.Side);
		const double cells = side * (2.0 / std::numbers::pi);
		// A cell weighs by the square of the tangent of the angle to it, which no face changes.
		const double reach = REACH / cells, share = 1.0 / (reach * reach);

		double total = 0.0, height = 0.0;
		PlanetPlace rise{}, shift{};
		// Of the weights, times what the cells hold: nothing, their height, moisture, rock, and whether
		// they are sea or lake. The first two of one face alone.
		Eight sums = Eight(0.0);
		double foldAlong = 0.0, foldAcross = 0.0, lake = 0.0;
		uint16_t level = PlanetCell::NO_WATER;
		// Two ways along the ground, to add up folds in.
		PlanetPlace east{}, north{};
		const std::array<FoldWay, FOLDS> &folds = FoldWays();
		if constexpr (All) {
			const bool upright = std::abs(way[1]) < 0.7;
			east = Unit(upright ? PlanetPlace{way[2], 0.0, -way[0]} : PlanetPlace{0.0, -way[2], way[1]});
			north = {
				way[1] * east[2] - way[2] * east[1],
				way[2] * east[0] - way[0] * east[2],
				way[0] * east[1] - way[1] * east[0]
			};
		}

		// All faces that have a cell in reach, which past the middle of one is that one alone.
		for (uint32_t face = 0; face < FACES; ++face) {
			const FaceAxes &axes = FACE_AXES[face];
			const double out = Dot(axes.Out, way);
			if (out < 0.5) continue;
			const double right = Dot(axes.Right, way), down = Dot(axes.Down, way);
			const double atX = right / out, atY = down / out;
			if (std::abs(atX) > 1.2 || std::abs(atY) > 1.2) continue;
			// How many columns and rows the reach is wide, and a little more.
			const double wide = 1.0 + atX * atX, high = 1.0 + atY * atY;
			const double overX = 1.05 * REACH * std::sqrt(1.0 + atY * atY / wide);
			const double overY = 1.05 * REACH * std::sqrt(1.0 + atX * atX / high);
			const double column = AngleOf(atX) * cells + 0.5 * side - 0.5;
			const double row = AngleOf(atY) * cells + 0.5 * side - 0.5;
			const int32_t fromX = std::max(int32_t(std::floor(column - overX)) + 1, 0);
			const int32_t fromY = std::max(int32_t(std::floor(row - overY)) + 1, 0);
			const int32_t toX = std::min(int32_t(std::floor(column + overX)), side - 1);
			const int32_t toY = std::min(int32_t(std::floor(row + overY)), side - 1);
			if (fromX > toX || fromY > toY) continue;

			const PlanetCell *const cellsOfFace = Held.data() + size_t(face) * size_t(side) * size_t(side);
			// The ways to add up folds in, along the axes of the face.
			const double rightEast = Dot(axes.Right, east), rightNorth = Dot(axes.Right, north);
			const double downEast = Dot(axes.Down, east), downNorth = Dot(axes.Down, north);
			double sum = 0.0, high0 = 0.0;
			sums = sums * Eight(0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0);
			// By the axes of the face: of how the weights grow, and of that times the heights.
			Eight turned = Eight(0.0);
			for (int32_t y = fromY; y <= toY; ++y) {
				const double tangentY = Tangents[size_t(y)];
				const double level0 = out + tangentY * down, under = 1.0 + tangentY * tangentY;
				const PlanetCell *const line = cellsOfFace + size_t(y) * size_t(side);
				for (int32_t x = fromX; x <= toX; ++x) {
					const double tangentX = Tangents[size_t(x)];
					const double along = level0 + tangentX * right, square = under + tangentX * tangentX;
					const double scaled = square / (along * along);
					const double near = 1.0 - (scaled - 1.0) * share;
					if (near <= 0.0) continue;
					const PlanetCell &cell = line[x];
					const double weight = near * near * near, tall = cell.Height;
					if constexpr (For == Asked::Height) {
						sum += weight, high0 += weight * tall;
						continue;
					}
					const bool isLake = cell.IsLake();
					sums = sums + Eight(weight) * Eight(
													  1.0,
													  tall,
													  double(cell.Moisture),
													  double(cell.Way >> 4),
													  cell.IsSea() ? 1.0 : 0.0,
													  isLake ? 1.0 : 0.0,
													  0.0,
													  0.0
												  );
					if (isLake) {
						// Two lakes do not lie this near each other in a map we bake.
						if (level != cell.Water && weight > lake) level = cell.Water;
						lake = std::max(lake, weight);
					}
					if constexpr (!All) continue;
					// How the weight grows along each axis of the face, but for a factor.
					const double turn = near * near * scaled / along, lift = turn * tall;
					turned = turned + Eight(turn, turn, turn, 0.0, lift, lift, lift, 0.0) *
										  Eight(1.0, tangentX, tangentY, 0.0, 1.0, tangentX, tangentY, 0.0);
					if (const uint32_t young = cell.Fold >> 5; young != 0) {
						const FoldWay &fold = folds[cell.Fold & 31];
						const double toEast = fold.Right * rightEast + fold.Down * downEast;
						const double toNorth = fold.Right * rightNorth + fold.Down * downNorth;
						const double much =
							weight * young / std::max(toEast * toEast + toNorth * toNorth, 1.0e-9);
						foldAlong += much * (toEast * toEast - toNorth * toNorth);
						foldAcross += much * 2.0 * toEast * toNorth;
					}
				}
			}
			if constexpr (For != Asked::Height) {
				const Eight::Lanes ofFace = sums.Out();
				sum = ofFace[0], high0 = ofFace[1];
			}
			if constexpr (All) {
				const Eight::Lanes ways = turned.Out();
				for (size_t axis = 0; axis < 3; ++axis) {
					const auto turnedBack = [&](const double *of) {
						return axes.Out[axis] * of[0] + axes.Right[axis] * of[1] + axes.Down[axis] * of[2];
					};
					shift[axis] += turnedBack(&ways[0]);
					rise[axis] += turnedBack(&ways[4]);
				}
			}
			total += sum, height += high0;
		}
		const Eight::Lanes held = sums.Out();
		const double moist = held[2], rock = held[3], sea = held[4], lakes = held[5];

		PlanetMapPlace place;
		// Only a way that is none has no cell near it.
		if (!(total > 0.0)) return place;
		const double mean = height / total;
		place.Height = double(Numbers.Lowest) + mean * Step;
		if constexpr (For == Asked::Height) return place;
		place.Sea = sea / total;
		place.Lake = lakes / total;
		if (level != PlanetCell::NO_WATER) place.Water = double(Numbers.Lowest) + level * Step;
		place.Moisture = moist / total / 255.0;
		place.Rock = rock / total / 15.0;
		if constexpr (!All) return place;
		PlanetPlace up;
		for (size_t axis = 0; axis < 3; ++axis)
			up[axis] = rise[axis] - mean * shift[axis];
		const double out = Dot(up, way);
		const double scale = 6.0 * share / total * Step / double(Numbers.Radius);
		for (size_t axis = 0; axis < 3; ++axis)
			place.Slope[axis] = (up[axis] - out * way[axis]) * scale;
		const double folded = std::sqrt(foldAlong * foldAlong + foldAcross * foldAcross);
		if (folded > 1.0e-9) {
			place.Folded = std::min(folded / total / 7.0, 1.0);
			// Half the angle.
			const double cosine = foldAlong / folded;
			const double half = std::sqrt(std::max(0.5 + 0.5 * cosine, 0.0));
			const double rest =
				std::sqrt(std::max(0.5 - 0.5 * cosine, 0.0)) * (foldAcross < 0.0 ? -1.0 : 1.0);
			for (size_t axis = 0; axis < 3; ++axis)
				place.Fold[axis] = east[axis] * half + north[axis] * rest;
		}
		return place;
	}

	PlanetMapPlace PlanetMap::At(const PlanetPlace &way) const {
		return Gather<Asked::All>(way);
	}

	PlanetMapPlace PlanetMap::SoilAt(const PlanetPlace &way) const {
		return Gather<Asked::Soil>(way);
	}

	double PlanetMap::HeightAt(const PlanetPlace &way) const {
		return Gather<Asked::Height>(way).Height;
	}

	namespace {
		PlanetMaps &MapsOf(ecs::Store &store) {
			if (!store.HasResource<PlanetMaps>()) store.SetResource(PlanetMaps{});
			return *store.ResourceMutable<PlanetMaps>();
		}
	}

	std::shared_ptr<const PlanetMap> PlanetMapOf(ecs::Store &store, core::Name name) {
		if (const auto *maps = store.Resource<PlanetMaps>(); maps != nullptr && name.IsValid())
			for (const PlanetMaps::Row &row : maps->Rows)
				if (row.Name == name) return row.Map;
		return nullptr;
	}

	void SetPlanetMap(PlanetMaps &maps, core::Name name, std::shared_ptr<const PlanetMap> map) {
		if (!name.IsValid()) return;
		if (map != nullptr) {
			std::erase(maps.Refused, name);
			std::erase(maps.Told, name);
		}
		const auto held = std::ranges::find(maps.Rows, name, &PlanetMaps::Row::Name);
		if (held == maps.Rows.end()) {
			if (map != nullptr) maps.Rows.push_back({name, std::move(map)});
		} else if (map == nullptr) {
			maps.Rows.erase(held);
		} else if (held->Map->Signature() != map->Signature()) {
			held->Map = std::move(map);
		}
	}

	void SetPlanetMap(ecs::Store &store, core::Name name, std::shared_ptr<const PlanetMap> map) {
		SetPlanetMap(MapsOf(store), name, std::move(map));
	}

	void MergePlanetMaps(ecs::Store &store, const PlanetMaps &from) {
		for (const PlanetMaps::Row &row : from.Rows)
			SetPlanetMap(store, row.Name, row.Map);
		for (const core::Name name : from.Refused)
			RefusePlanetMap(store, name);
	}

	void RefusePlanetMap(PlanetMaps &maps, core::Name name) {
		if (!name.IsValid() ||
			std::ranges::find(maps.Rows, name, &PlanetMaps::Row::Name) != maps.Rows.end() ||
			std::ranges::find(maps.Refused, name) != maps.Refused.end())
			return;
		maps.Refused.push_back(name);
	}

	void RefusePlanetMap(ecs::Store &store, core::Name name) {
		RefusePlanetMap(MapsOf(store), name);
	}

	void CompletePlanetMaps(ecs::Store &store) {
		if (const auto *maps = store.Resource<PlanetMaps>(); maps == nullptr || !maps->Complete)
			MapsOf(store).Complete = true;
	}

	PlanetLand PlanetLandOf(ecs::Store &store, const TerrainPlanet &planet) {
		if (!planet.Map.IsValid()) return {};
		const bool follows = store.AdoptOnly();
		if (follows && planet.LandState != PlanetLandState::Known) return {planet.LandState, nullptr};
		if (auto map = PlanetMapOf(store, planet.Map); map != nullptr) {
			// Its rivers take a moment to lay, and no tick waits for that.
			if (!PlanetGround::Ready(planet, map)) return {PlanetLandState::Awaited, nullptr};
			return {PlanetLandState::Known, std::move(map)};
		}
		const auto *maps = store.Resource<PlanetMaps>();
		const bool never =
			!follows && maps != nullptr &&
			(maps->Complete || std::ranges::find(maps->Refused, planet.Map) != maps->Refused.end());
		return {never ? PlanetLandState::Missing : PlanetLandState::Awaited, nullptr};
	}
}
