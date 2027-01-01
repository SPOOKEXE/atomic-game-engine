#pragma once

// The baked map of a round body: the coarse shape of its land, its lakes, its climate and
// the way its mountains were folded.
//
// The map is six faces of `Side` by `Side` cells round a cube, each cell as wide an angle as
// the next. It never changes once made. `PlanetBake.hpp` makes one, `Write` and `Read` are
// its file, and whoever hosts a world puts it into the world with `SetPlanetMap`: this
// module reads no files.
//
// `At` smooths over the cells near a place by how far from it they are on the ball, and not
// by their rows. So it has no seam at the edges and corners of the faces, and its slope is
// as smooth as its height. All of it gives the same bits on every machine.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/scene/planets/Planets.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::scene {
	// How many cells a face of a map may have along a side, which is a power of two.
	inline constexpr std::array<uint32_t, 2> PLANET_MAP_SIDE{64, 8192};

	// One place of a map, as it is kept: eight bytes.
	struct PlanetCell {
		// From `Lowest` to `Highest` in even steps.
		uint16_t Height = 0;
		// `NO_WATER`, `SEA`, or the level of a lake in the steps of `Height`. The dry cells
		// round a lake have its level as well, so whoever stands at its shore knows it.
		uint16_t Water = 0;
		// 0 is a desert, 255 a rain forest.
		uint8_t Moisture = 0;
		// Water that runs through: see `PlanetMap::FlowOf`.
		uint8_t Flow = 0;
		// Low four bits: the neighbour it runs to, or `NOWHERE`. High four: how hard its rock is.
		uint8_t Way = 0;
		// Low five bits: along what the land was folded, in 32nds of half a turn from the face's
		// first axis to its second. High three: 0 for never, then 1 for long ago to 7 for now.
		uint8_t Fold = 0;

		static constexpr uint16_t NO_WATER = 0, SEA = 1;
		static constexpr uint8_t NOWHERE = 8;

		bool IsSea() const {
			return Water == SEA;
		}
		// Whether the water of a lake stands over it.
		bool IsLake() const {
			return Water > SEA && Water > Height;
		}
		bool operator==(const PlanetCell &) const = default;
	};

	// What a map says of itself.
	struct PlanetMapAbout {
		uint32_t Side = PLANET_MAP_SIDE[0];
		// What it was baked from.
		//@{
		uint32_t Seed = 1;
		uint32_t Plates = 0;
		float Radius = 1'000'000.0f;
		float SeaLevel = 0.0f;
		float Temperature = 15.0f;
		float LandShare = 0.0f;
		float Age = 0.0f;
		bool HasSea = true;
		//@}
		// Metres over the `Radius` that the steps of a height go from and to.
		float Lowest = 0.0f, Highest = 1.0f;

		bool operator==(const PlanetMapAbout &) const = default;
	};

	// A map at one place, smoothed.
	struct PlanetMapPlace {
		// Metres over the `Radius`.
		double Height = 0.0;
		// The way up, and as long as the land rises for each metre along it.
		PlanetPlace Slope{};
		// 0 to 1, how much of what lies round it is sea, and how much the lake whose level
		// `Water` is.
		//@{
		double Sea = 0.0;
		double Lake = 0.0;
		double Water = 0.0;
		//@}
		// As in `PlanetClimate`.
		//@{
		double Moisture = 0.0;
		double Rock = 0.0;
		//@}
		// Along the chains, of length one, and how plainly: 0 is land that was never folded, or
		// where two ways meet, 1 a young chain. A way and its opposite are the same fold.
		//@{
		PlanetPlace Fold{};
		double Folded = 0.0;
		//@}
	};

	// One baked map, which never changes once made.
	class PlanetMap {
	  public:
		// @param about `Lowest` and `Highest` as the cells have them.
		// @param cells Face by face, row by row: six times `Side` times `Side`.
		// @return Null when a number is out of its range or the cells are too few or too many.
		static std::shared_ptr<const PlanetMap>
		Make(const PlanetMapAbout &about, std::vector<PlanetCell> cells);

		// Reads a file from anywhere. Bytes that are not a whole map give null and leave nothing.
		//
		// @param why Told what was wrong with them, or null.
		// @param widest The largest side to take. A few kilobytes may ask for 3 GB at the
		//        largest a file can have, so whoever reads what a stranger sends says less.
		// @threadsafe
		static std::shared_ptr<const PlanetMap> Read(
			std::span<const std::byte> bytes, std::string *why = nullptr, uint32_t widest = PLANET_MAP_SIDE[1]
		);

		// The same map gives the same bytes. Uses the workers.
		std::vector<std::byte> Write() const;

		const PlanetMapAbout &About() const {
			return Numbers;
		}
		std::span<const PlanetCell> Cells() const {
			return Held;
		}
		// Of the numbers and every cell. Never zero.
		uint64_t Signature() const {
			return Key;
		}

		// How the cells lie on the ball. A cell's number counts faces, then rows.
		//@{
		static constexpr uint32_t FACES = 6;
		// The text a file names a face by: "+X", "-X", "+Y", "-Y", "+Z" and "-Z". Rows and
		// columns run as the texels of a cube picture do.
		static const char *FaceName(uint32_t face);
		// The way out through the middle of a cell, of length one.
		PlanetPlace WayOf(uint32_t cell) const;
		uint32_t CellAt(const PlanetPlace &way) const;
		// The tangent of the angle from the middle of a face to each of its columns, or rows.
		std::span<const double> Columns() const {
			return Tangents;
		}
		// Whether `At` may find a lake at a place of this cell, or one that lies up to two cells
		// from there. Costs nothing, and most land has none.
		bool LakeNear(uint32_t cell) const {
			return (Lakes[cell / 64] >> (cell % 64) & 1) != 0;
		}
		// The cell next to one: ways 0 to 3 go along a row or a column and 4 to 7 slantwise.
		// Slantwise over a corner of the cube there is none, which is `NO_CELL`.
		static uint32_t Beside(uint32_t side, uint32_t cell, uint32_t way);
		static constexpr uint32_t NO_CELL = std::numeric_limits<uint32_t>::max();
		//@}

		// Metres over the `Radius`.
		//@{
		double HeightOf(const PlanetCell &cell) const {
			return double(Numbers.Lowest) + cell.Height * Step;
		}
		// Of a lake's cells.
		double WaterOf(const PlanetCell &cell) const {
			return double(Numbers.Lowest) + cell.Water * Step;
		}
		//@}
		// Cubic metres a second that run through a cell, from 0.01 on in steps of an eighth of a
		// doubling.
		//@{
		static double FlowOf(uint8_t flow);
		static uint8_t FlowCode(double cubicMetresASecond);
		//@}

		// @param way Of length one.
		// @threadsafe
		PlanetMapPlace At(const PlanetPlace &way) const;
		// `At` but for the `Slope` and the folds, for about half: what grows there asks for no more.
		// @threadsafe
		PlanetMapPlace SoilAt(const PlanetPlace &way) const;
		// The height of `At` alone, for less.
		// @threadsafe
		double HeightAt(const PlanetPlace &way) const;

	  private:
		// Only `Make` and `Read` make one.
		struct Token {};

	  public:
		PlanetMap(Token, const PlanetMapAbout &about, std::vector<PlanetCell> cells);

	  private:
		enum class Asked : uint8_t { Height, Soil, All };
		template <Asked For> PlanetMapPlace Gather(const PlanetPlace &way) const;

		PlanetMapAbout Numbers;
		std::vector<PlanetCell> Held;
		// The tangent of each column's angle from the middle of a face.
		std::vector<double> Tangents;
		// Of `LakeNear`, 64 cells to a word.
		std::vector<uint64_t> Lakes;
		double Step = 1.0;
		uint64_t Key = 1;
	};

	// The maps a world has, by the name a planet asks for. Filled by its host, as
	// `CollisionShapes` is, and never saved or sent.
	struct PlanetMaps {
		// A map and the name a planet asks for it by.
		struct Row {
			core::Name Name;
			std::shared_ptr<const PlanetMap> Map;
		};
		std::vector<Row> Rows;
		// Names that no map will ever come for: not there, or not to be read.
		std::vector<core::Name> Refused;
		// Of those, the ones somebody was told about.
		std::vector<core::Name> Told;
		// Whether the host puts in everything it has before the tick that asks for it, as a server
		// does. Then a map that is not here never comes.
		bool Complete = false;
	};

	// The map of that name, or null when the world has none.
	std::shared_ptr<const PlanetMap> PlanetMapOf(ecs::Store &store, core::Name name);
	// Puts a map under a name, or takes it out when `map` is null. The same map read twice is
	// held once: the first stays. One that comes after it was refused counts.
	//@{
	void SetPlanetMap(PlanetMaps &maps, core::Name name, std::shared_ptr<const PlanetMap> map);
	void SetPlanetMap(ecs::Store &store, core::Name name, std::shared_ptr<const PlanetMap> map);
	//@}
	// Gives a world every map a host holds, beside those it has, and what it refused.
	void MergePlanetMaps(ecs::Store &store, const PlanetMaps &from);
	// Says that no map will ever come for a name, unless it is there already. Said by the host once
	// it knows, and never because time went by.
	//@{
	void RefusePlanetMap(PlanetMaps &maps, core::Name name);
	void RefusePlanetMap(ecs::Store &store, core::Name name);
	//@}
	// Sets `PlanetMaps::Complete`.
	void CompletePlanetMaps(ecs::Store &store);

	// What the land of a body is made from here and now.
	struct PlanetLand {
		PlanetLandState State = PlanetLandState::Known;
		// Null as well where the body names none, or the state says so.
		std::shared_ptr<const PlanetMap> Map;
	};
	// Whoever makes ground, or says anything of it, asks this and not `PlanetMapOf`.
	//
	// In an authority the state follows from the maps it has. A replica takes what its server
	// says, and waits for as long as it has not got a map the server does have. In both the ground
	// of a map waits until workers have laid its rivers, `PlanetGround::Ready`.
	PlanetLand PlanetLandOf(ecs::Store &store, const TerrainPlanet &planet);
}
