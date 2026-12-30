// See `PlanetBake.hpp`.

#include "Climate.hpp"
#include "Rain.hpp"
#include "Shape.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/scene/planets/PlanetBake.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <numeric>
#include <optional>
#include <utility>

namespace engine::scene {
	namespace bake {
		namespace {
			// Cells along a face that the climate is worked out on, and the coarsest that is rained
			// on. A smaller map takes its own.
			constexpr uint32_t CLIMATE_SIDE = 128, FIRST_SIDE = 256;
			constexpr double SECONDS_A_YEAR = 31'557'600.0;
			// Metres that land lies over the sea at least, and the sea's floor under it.
			constexpr double SHORE = 2.0;

			class Clock {
			  public:
				double Lap() {
					const auto now = std::chrono::steady_clock::now();
					return std::chrono::duration<double>(now - std::exchange(Last, now)).count();
				}

			  private:
				std::chrono::steady_clock::time_point Last = std::chrono::steady_clock::now();
			};

			// A lake that stays: cells of one hollow.
			struct Lake {
				std::vector<uint32_t> Cells;
				float Level = 0.0f;
				bool Closed = false;
			};

			class Maker {
			  public:
				Maker(const TerrainPlanet &planet, const PlanetBakeOptions &options)
					: Numbers(SanitizedPlanet(planet)), Options(options), Told{options},
					  Seed(detail::Mix(uint64_t(Numbers.Seed) + 0xa54ff53a5f1d36f1ull)),
					  // Mountains of a small ball are lower, or they would be needles.
					  Tall(std::clamp(double(Numbers.Radius) / 600'000.0, 1.0e-3, 1.0)),
					  Sky(std::min(CLIMATE_SIDE, options.Side)) {}

				std::shared_ptr<const PlanetMap> Make(PlanetBakeReport &report);

			  private:
				bool Drift();
				bool MeetShare();
				bool Weather();
				// The land at one size of map: from the one half as fine, or from nothing.
				Land LandAt(const Grid &grid, const Land *before) const;
				std::vector<PlanetCell> Finish(const Grid &grid, Land &land, PlanetBakeReport &report);
				std::vector<Lake> FindLakes(
					const Grid &grid,
					const Land &land,
					const std::vector<float> &floor,
					const Drainage &drainage
				) const;
				// Leaves only as much of a lake as `area` says, on a ball of radius one.
				void Shrink(const Grid &grid, const std::vector<float> &floor, double area, Lake &lake) const;
				// `PlanetCell::Fold` of a fold at a place of a face.
				static uint8_t FoldCode(uint32_t face, const Vec &way, const ShapePlace &place) {
					const double much = place.Folded * 7.0;
					if (much < 0.35) return 0;
					const FaceAxes &axes = FACE_AXES[face];
					const PlanetPlace at = Place(way), fold = Place(place.Fold);
					// The way it goes on the plane of the face, on which a place lies at its tangents.
					const double out = detail::Dot(axes.Out, at), off = detail::Dot(axes.Out, fold) / out;
					const double x = detail::Dot(axes.Right, fold) - detail::Dot(axes.Right, at) * off;
					const double y = detail::Dot(axes.Down, fold) - detail::Dot(axes.Down, at) * off;
					const int turn = int(std::lround(std::atan2(y, x) / std::numbers::pi * 32.0) + 64) % 32;
					return uint8_t(std::clamp(int(much + 0.65), 1, 7) << 5 | turn);
				}
				// Metres a year.
				double RainAt(const Vec &way) const {
					return Rain.empty() ? 0.0 : Sky.Between(Rain, way);
				}
				double RunsOff(double rain, double thirst) const {
					// What is left of the rain when the air took what it could (Turc).
					const double part = rain / std::max(thirst, 0.05);
					return rain - rain / std::sqrt(std::max(0.9 + part * part, 1.0));
				}

				TerrainPlanet Numbers;
				const PlanetBakeOptions &Options;
				Watch Told;
				uint64_t Seed;
				double Tall;
				PlanetMapAbout About;
				std::optional<Spread> Places;
				std::vector<Crust> Held;
				std::optional<Shape> Form;
				const Grid Sky;
				std::vector<float> Rain;
			};

			// Seas too small to be one become hollows in the land.
			//
			// @return The area that was closed, on a ball of radius one.
			double CloseSmallSeas(const Grid &grid, std::vector<float> &heights, double shore) {
				constexpr double SMALLEST = 0.0004 * 4.0 * std::numbers::pi;
				std::vector<uint8_t> seen(grid.Count, 0);
				std::vector<uint32_t> sea;
				double closed = 0.0;
				bool any = false;
				for (uint32_t first = 0; first < grid.Count; ++first) {
					if (heights[first] >= 0.0f || seen[first] != 0) continue;
					sea.assign(1, first);
					seen[first] = 1;
					double area = 0.0;
					for (size_t at = 0; at < sea.size(); ++at) {
						area += grid.AreaOf(sea[at]);
						for (uint32_t way = 0; way < 4; ++way) {
							const uint32_t beside = grid.Beside(sea[at], way);
							if (heights[beside] >= 0.0f || seen[beside] != 0) continue;
							seen[beside] = 1;
							sea.push_back(beside);
						}
					}
					if (area >= SMALLEST) {
						any = true;
						continue;
					}
					closed += area;
					for (const uint32_t cell : sea)
						heights[cell] = float(shore);
				}
				// Water has to end somewhere.
				if (!any) *std::ranges::min_element(heights) = -float(shore);
				return closed;
			}

			bool Maker::Drift() {
				const uint32_t samples = Options.Samples != 0
											 ? std::clamp(Options.Samples, 2'000u, 1'000'000u)
											 : PLANET_BAKE_PLACES;
				Places.emplace(samples);
				Held = DriftPlates(Numbers, *Places, Told);
				return !Held.empty();
			}

			// Moves the sea until as much land is over it as was asked for.
			bool Maker::MeetShare() {
				if (!Told.Tell(PlanetBakeStep::Shape, 0.0)) return false;
				Form.emplace(Numbers, *Places, Held);
				const Grid grid(std::min(FIRST_SIDE, Options.Side));
				std::vector<float> heights(grid.Count);
				const double finest = 0.5 * std::numbers::pi * EARTH / grid.Side;
				Each(grid.Count, 64, [&](size_t cell) {
					heights[cell] = float(Form->At(grid.WayOf(cell), finest).Height);
				});
				std::vector<uint32_t> order(grid.Count);
				std::iota(order.begin(), order.end(), 0u);
				std::ranges::sort(order, [&](uint32_t a, uint32_t b) {
					return heights[a] != heights[b] ? heights[a] < heights[b] : a < b;
				});
				const double all = 4.0 * std::numbers::pi, asked = (1.0 - double(Numbers.LandShare)) * all;
				double under = asked;
				// The second time with room for the small seas that the first left.
				for (int round = 0; round < 2; ++round) {
					double left = under;
					Form->Shift = double(heights[order.back()]) + 500.0;
					for (const uint32_t cell : order)
						if ((left -= grid.AreaOf(cell)) < 0.0) {
							Form->Shift = double(heights[cell]);
							break;
						}
					if (Numbers.LandShare >= 1.0f) Form->Shift = double(heights[order.front()]) - 50.0;
					std::vector<float> over(grid.Count);
					for (size_t cell = 0; cell < grid.Count; ++cell)
						over[cell] = heights[cell] - float(Form->Shift);
					if (round == 0 && Numbers.LandShare < 1.0f)
						under = asked + CloseSmallSeas(grid, over, 1.0);
				}
				return Told.Tell(PlanetBakeStep::Shape, 1.0);
			}

			bool Maker::Weather() {
				if (!Numbers.HasAir) return !Told.Stopped();
				std::vector<float> heights(Sky.Count);
				const double finest = 0.5 * std::numbers::pi * EARTH / Sky.Side;
				Each(Sky.Count, 64, [&](size_t cell) {
					heights[cell] = float(Form->At(Sky.WayOf(cell), finest).Height * Tall);
				});
				Rain = RainOver(Numbers, Sky, heights, Told);
				return !Rain.empty();
			}

			Land Maker::LandAt(const Grid &grid, const Land *before) const {
				Land land;
				const size_t count = grid.Count;
				land.Given.resize(count), land.Height.resize(count), land.Runs.resize(count);
				land.Rock.resize(count), land.Steep.resize(count), land.Fold.resize(count);
				const double finest = 0.5 * std::numbers::pi * EARTH / grid.Side;
				const bool whole = Each(count, 256, Told, [&](size_t cell) {
					const Vec way = grid.WayOf(cell);
					const ShapePlace place = Form->At(way, finest);
					const double height = place.Height * Tall;
					// Land that is barely over the sea is over it plainly.
					land.Given[cell] = float(
						height >= 0.0 ? std::max(height, 1.5 * SHORE * Tall) : std::min(height, -SHORE * Tall)
					);
					land.Rock[cell] = float(place.Rock), land.Steep[cell] = float(place.Steep);
					land.Runs[cell] = float(RunsOff(RainAt(way), ThirstOf(WarmthAt(Numbers, way, height))));
					land.Fold[cell] = FoldCode(uint32_t(cell / (size_t(grid.Side) * grid.Side)), way, place);
				});
				if (!whole) return land;
				(void)CloseSmallSeas(grid, land.Given, 1.5 * SHORE * Tall);
				Each(count, 1'024, [&](size_t cell) {
					land.Height[cell] =
						before != nullptr
							? std::max(float(grid.Widened(before->Height, uint32_t(cell))), 0.0f)
							: std::max(land.Given[cell], 0.0f);
				});
				return land;
			}

			std::vector<Lake> Maker::FindLakes(
				const Grid &grid, const Land &land, const std::vector<float> &floor, const Drainage &drainage
			) const {
				const auto least = float(SHORE * Tall);
				const auto wet = [&](uint32_t cell) {
					return !land.IsSea(cell) && drainage.Level[cell] - floor[cell] > least;
				};
				std::vector<Lake> found;
				std::vector<uint8_t> seen(grid.Count, 0);
				for (uint32_t first = 0; first < grid.Count; ++first) {
					if (seen[first] != 0 || !wet(first)) continue;
					Lake lake{{first}, drainage.Level[first], false};
					seen[first] = 1;
					for (size_t at = 0; at < lake.Cells.size(); ++at)
						for (uint32_t way = 0; way < 8; ++way) {
							const uint32_t beside = grid.Beside(lake.Cells[at], way);
							if (beside == PlanetMap::NO_CELL || seen[beside] != 0 || !wet(beside) ||
								drainage.Level[beside] != lake.Level)
								continue;
							seen[beside] = 1;
							lake.Cells.push_back(beside);
						}
					if (lake.Cells.size() >= (grid.Side >= 512 ? 4u : 2u)) found.push_back(std::move(lake));
				}
				std::ranges::sort(found, [](const Lake &a, const Lake &b) {
					return a.Cells.size() != b.Cells.size() ? a.Cells.size() > b.Cells.size()
															: a.Cells[0] < b.Cells[0];
				});

				// Lakes keep two cells apart, or nobody could tell whose shore is whose.
				std::ranges::fill(seen, uint8_t(0));
				const auto each = [&](uint32_t cell, auto &&with) {
					for (uint32_t way = 0; way < 8; ++way)
						if (const uint32_t beside = grid.Beside(cell, way); beside != PlanetMap::NO_CELL)
							with(beside);
				};
				std::vector<Lake> kept;
				for (Lake &lake : found) {
					bool clear = true;
					for (const uint32_t cell : lake.Cells)
						clear &= seen[cell] == 0;
					if (!clear) continue;

					// In a dry land the sun takes more than comes in, and a smaller salt lake is left.
					double comes = 0.0, area = 0.0;
					for (const uint32_t cell : lake.Cells)
						comes = std::max(comes, double(drainage.Water[cell])), area += grid.AreaOf(cell);
					const Vec way = grid.WayOf(lake.Cells[0]);
					const double thirst = ThirstOf(WarmthAt(Numbers, way, double(lake.Level)));
					const double loses = 1.2 * thirst - RainAt(way);
					if (loses > 0.0 && comes < loses * area) Shrink(grid, floor, comes / loses, lake);
					for (const uint32_t cell : lake.Cells) {
						seen[cell] = 1;
						each(cell, [&](uint32_t beside) {
							seen[beside] = 1;
							each(beside, [&](uint32_t next) { seen[next] = 1; });
						});
					}
					kept.push_back(std::move(lake));
				}
				return kept;
			}

			void
			Maker::Shrink(const Grid &grid, const std::vector<float> &floor, double area, Lake &lake) const {
				std::vector<uint32_t> inside = lake.Cells;
				std::ranges::sort(inside);
				// From its deepest cell up, always the lowest one beside.
				using Row = std::pair<float, uint32_t>;
				std::vector<Row> open;
				std::vector<uint32_t> known, taken;
				const auto offer = [&](uint32_t cell) {
					if (!std::ranges::binary_search(inside, cell)) return;
					const auto at = std::ranges::lower_bound(known, cell);
					if (at != known.end() && *at == cell) return;
					known.insert(at, cell);
					open.push_back({floor[cell], cell});
					std::ranges::push_heap(open, std::greater<>{});
				};
				offer(*std::ranges::min_element(lake.Cells, [&](uint32_t a, uint32_t b) {
					return floor[a] != floor[b] ? floor[a] < floor[b] : a < b;
				}));
				float top = floor[known[0]];
				double held = 0.0;
				const auto step = float(SHORE * Tall);
				while (!open.empty() &&
					   (held < area || taken.size() < 3 || open.front().first < top + step)) {
					const auto [height, cell] = open.front();
					std::ranges::pop_heap(open, std::greater<>{});
					open.pop_back();
					top = std::max(top, height), held += grid.AreaOf(cell);
					taken.push_back(cell);
					for (uint32_t way = 0; way < 8; ++way)
						if (const uint32_t beside = grid.Beside(cell, way); beside != PlanetMap::NO_CELL)
							offer(beside);
				}
				lake.Closed = true;
				if (!open.empty()) lake.Level = std::min(open.front().first, top + 20.0f * float(Tall));
				lake.Cells = std::move(taken);
			}

			std::vector<PlanetCell> Maker::Finish(const Grid &grid, Land &land, PlanetBakeReport &report) {
				const size_t count = grid.Count;
				const auto finest = 0.5 * std::numbers::pi * EARTH / grid.Side;
				// The floors of hollows, some of which the rivers have filled with silt.
				std::vector<float> floor(count);
				std::vector<uint8_t> ends(count);
				const bool whole = Each(count, 1'024, Told, [&](size_t cell) {
					ends[cell] = land.IsSea(cell) ? 1 : 0;
					if (land.IsSea(cell)) {
						floor[cell] = land.Given[cell];
						return;
					}
					const Vec way = grid.WayOf(cell);
					double height = std::max(double(land.Height[cell]), 1.5 * SHORE * Tall);
					const double empty = Step(-0.25, 0.35, Hills(Seed + 1, way, 1'300.0, 3));
					const double deep = std::max(double(land.Given[cell]), height - 700.0 * Tall);
					double bed = std::min(height, Mix(height, deep, empty));
					// Ice has scraped hollows into level land where it is cold.
					const double cold = 1.0 - Step(-3.0, 5.0, WarmthAt(Numbers, way, height));
					if (cold > 0.0 && Numbers.HasAir) {
						const double spots = Hills(Seed + 2, way, finest * 9.0, 3);
						bed -= cold * 60.0 * Tall * Step(0.3, 0.7, spots);
					}
					// Nor is there a hollow beside the sea, or it would run in.
					bool beach = false;
					for (uint32_t to = 0; to < 8 && !beach; ++to)
						if (const uint32_t beside = grid.Beside(uint32_t(cell), to);
							beside != PlanetMap::NO_CELL)
							beach = land.IsSea(beside);
					floor[cell] = float(std::max(bed, beach ? 1.5 * SHORE * Tall : -400.0 * Tall));
				});
				if (!whole) return {};
				// The sea is level, whatever its floor is.
				std::vector<float> &surface = land.Height;
				Each(count, 4'096, [&](size_t cell) {
					surface[cell] = ends[cell] != 0 ? 0.0f : floor[cell];
				});
				Drainage drainage(grid);
				std::vector<Lake> lakes;
				if (Numbers.HasSea && Numbers.HasAir) {
					if (!drainage.Flood(surface, ends, 0.0, Seed, Told)) return {};
					drainage.Gather(land.Runs);
					if (!Told.Tell(PlanetBakeStep::Water, 0.3)) return {};
					lakes = FindLakes(grid, land, floor, drainage);
				}

				// Every other hollow is full of silt, and a salt lake is an end like the sea.
				std::vector<uint8_t> isLake(count, 0);
				for (const Lake &lake : lakes)
					for (const uint32_t cell : lake.Cells) {
						isLake[cell] = 1;
						if (lake.Closed) ends[cell] = 1, surface[cell] = lake.Level;
					}
				if (!Told.Tell(PlanetBakeStep::Water, 0.5)) return {};
				if (!drainage.Flood(surface, ends, 0.0, Seed, Told)) return {};
				drainage.Steepen(Seed + 3);
				drainage.Uncross();
				drainage.Gather(land.Runs);

				// Into cells.
				double lowest = -1.0 * Tall, highest = 1.0 * Tall;
				for (size_t cell = 0; cell < count; ++cell) {
					const double height = isLake[cell] == 0 && ends[cell] == 0 ? double(drainage.Level[cell])
																			   : double(floor[cell]);
					lowest = std::min(lowest, height), highest = std::max(highest, height);
				}
				const double most = double(Numbers.Radius) * double(PLANET_RELIEF_SHARE);
				About.Lowest = float(std::max(std::floor(lowest) + double(Numbers.SeaLevel), -most));
				About.Highest = float(std::min(std::ceil(highest) + double(Numbers.SeaLevel), most));
				const double low = double(About.Lowest) - double(Numbers.SeaLevel);
				const double step = (double(About.Highest) - double(About.Lowest)) / 65'535.0;
				const auto code = [&](double height) {
					return uint16_t(std::clamp(std::floor((height - low) / step + 0.5), 0.0, 65'535.0));
				};
				const uint16_t shore = code(0.0);
				std::vector<PlanetCell> cells(count);
				const double square = double(Numbers.Radius) * double(Numbers.Radius) / SECONDS_A_YEAR;
				const bool flows = Numbers.HasSea && Numbers.HasAir;
				const bool filled = Each(count, 512, Told, [&](size_t at) {
					PlanetCell &cell = cells[at];
					const Vec way = grid.WayOf(at);
					const bool sea = land.IsSea(at), closed = !sea && ends[at] != 0;
					double height = 0.0, level = 0.0;
					if (sea) {
						height = double(floor[at]);
						cell.Height = std::min(code(height), uint16_t(std::max<int>(shore, 1) - 1));
						if (Numbers.HasSea) cell.Water = PlanetCell::SEA;
					} else if (isLake[at] != 0 && double(drainage.Level[at]) > double(floor[at])) {
						height = double(floor[at]), level = double(drainage.Level[at]);
						cell.Water = std::max(code(level), uint16_t(PlanetCell::SEA + 1));
						cell.Height = std::min(code(height), uint16_t(cell.Water - 1));
					} else {
						height = double(drainage.Level[at]);
						cell.Height = std::max(code(height), uint16_t(shore + 1));
					}
					const double rain = RainAt(way),
								 thirst = ThirstOf(WarmthAt(Numbers, way, std::max(height, 0.0)));
					// Half of the scale is as much rain as the air can take up again.
					const double damp = 1.08 * (1.0 - std::exp(-0.75 * rain / thirst));
					cell.Moisture = uint8_t(std::clamp(damp, 0.0, 1.0) * 255.0 + 0.5);
					const uint8_t to = flows && !sea && !closed ? drainage.Down[at] : PlanetCell::NOWHERE;
					cell.Way =
						uint8_t(uint32_t(std::clamp(double(land.Rock[at]), 0.0, 1.0) * 15.0 + 0.5) << 4 | to);
					cell.Flow =
						flows && !sea ? PlanetMap::FlowCode(double(drainage.Water[at]) * square) : uint8_t(0);
					cell.Fold = land.Fold[at];
				});
				if (!filled) return {};
				// The dry cells round a lake know its level.
				for (uint32_t at = 0; at < count; ++at) {
					if (!cells[at].IsLake()) continue;
					for (uint32_t way = 0; way < 8; ++way) {
						const uint32_t beside = grid.Beside(at, way);
						if (beside == PlanetMap::NO_CELL || cells[beside].Water != PlanetCell::NO_WATER)
							continue;
						cells[beside].Water = cells[at].Water;
						cells[beside].Height = std::max(cells[beside].Height, cells[at].Water);
					}
				}
				// Nor does what runs to a shore climb to it.
				for (const uint32_t at : drainage.Order) {
					const uint8_t way = cells[at].Way & 15;
					if (way == PlanetCell::NOWHERE || cells[at].IsLake()) continue;
					const PlanetCell &to = cells[grid.Beside(at, way)];
					if (to.IsSea()) continue;
					cells[at].Height = std::max(cells[at].Height, to.IsLake() ? to.Water : to.Height);
				}
				report.Lakes = lakes.size();
				report.SaltLakes = size_t(std::ranges::count_if(lakes, &Lake::Closed));
				double area = 0.0;
				for (uint32_t cell = 0; cell < count; ++cell)
					area += land.IsSea(cell) ? 0.0 : grid.AreaOf(cell);
				report.LandShare = area / (4.0 * std::numbers::pi);
				report.Highest = highest + double(Numbers.SeaLevel),
				report.Lowest = lowest + double(Numbers.SeaLevel);
				if (Options.KeepLayers) {
					report.Layers.Plate.resize(count), report.Layers.Age.resize(count);
					report.Layers.Uplift.resize(count);
					const bool known = Each(count, 256, Told, [&](size_t cell) {
						const Crust &crust = Held[size_t(Form->At(grid.WayOf(cell), finest).Near)];
						report.Layers.Plate[cell] = crust.Plate;
						report.Layers.Age[cell] = crust.Land ? crust.Rested : crust.Age;
						report.Layers.Uplift[cell] = crust.Lifted;
					});
					if (!known) return {};
				}
				return cells;
			}

			std::shared_ptr<const PlanetMap> Maker::Make(PlanetBakeReport &report) {
				Clock clock;
				const auto done = [&](PlanetBakeStep step) { report.Seconds[size_t(step)] += clock.Lap(); };
				if (!Drift()) return nullptr;
				done(PlanetBakeStep::Plates);
				if (!MeetShare()) return nullptr;
				done(PlanetBakeStep::Shape);
				if (!Weather()) return nullptr;
				done(PlanetBakeStep::Climate);

				// Coarse to fine: large valleys are found where it costs little.
				std::vector<uint32_t> sides;
				for (uint32_t side = std::clamp(Options.Side / 2, PLANET_MAP_SIDE[0], FIRST_SIDE);
					 side <= Options.Side;
					 side *= 2)
					sides.push_back(side);
				std::optional<Grid> grid;
				Land land;
				double before = 0.0;
				for (size_t size = 0; size < sides.size(); ++size) {
					grid.emplace(sides[size]);
					Land next = LandAt(*grid, size > 0 ? &land : nullptr);
					land = std::move(next);
					done(PlanetBakeStep::Shape);
					// Each size has four times the cells of the last.
					const double after = std::pow(0.4, double(sides.size() - 1 - size));
					if (Numbers.HasAir) {
						const int rounds = size == 0 ? 36 : std::max(14 - 4 * int(size), 4);
						WearDown(
							land,
							*grid,
							double(Numbers.Radius) / 1'000.0,
							Seed + 91,
							rounds,
							Told,
							before,
							after
						);
					}
					if (Told.Stopped()) return nullptr;
					before = after;
					done(PlanetBakeStep::Rain);
				}
				if (!Told.Tell(PlanetBakeStep::Water, 0.0)) return nullptr;
				About.Side = Options.Side;
				About.Seed = Numbers.Seed, About.Plates = Numbers.Plates;
				About.Radius = Numbers.Radius, About.SeaLevel = Numbers.SeaLevel;
				About.Temperature = Numbers.Temperature, About.LandShare = Numbers.LandShare;
				About.Age = Numbers.Age, About.HasSea = Numbers.HasSea;
				std::vector<PlanetCell> cells = Finish(*grid, land, report);
				if (cells.empty()) return nullptr;
				auto map = PlanetMap::Make(About, std::move(cells));
				done(PlanetBakeStep::Water);
				(void)Told.Tell(PlanetBakeStep::Water, 1.0);
				return map;
			}
		}
	}

	const char *Describe(PlanetBakeStep step) {
		switch (step) {
		case PlanetBakeStep::Plates:
			return "plates";
		case PlanetBakeStep::Shape:
			return "shape";
		case PlanetBakeStep::Climate:
			return "climate";
		case PlanetBakeStep::Rain:
			return "rain";
		case PlanetBakeStep::Water:
			return "water";
		}
		return "";
	}

	std::shared_ptr<const PlanetMap>
	BakePlanet(const TerrainPlanet &planet, const PlanetBakeOptions &options, PlanetBakeReport *report) {
		ENGINE_PROFILE_CAT("bake planet", core::ProfileCategory::Terrain);
		PlanetBakeOptions asked = options;
		asked.Side = std::bit_ceil(std::clamp(options.Side, PLANET_MAP_SIDE[0], PLANET_MAP_SIDE[1]));
		PlanetBakeReport made;
		auto map = bake::Maker(planet, asked).Make(made);
		if (report != nullptr) *report = std::move(made);
		return map;
	}
}
