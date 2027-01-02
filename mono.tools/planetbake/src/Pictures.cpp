#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <planetbake/Pictures.hpp>

namespace planetbake {
	namespace {
		using engine::scene::PlanetBakeLayers;
		using engine::scene::PlanetCell;
		using engine::scene::PlanetGround;
		using engine::scene::PlanetMap;
		using engine::scene::PlanetMapPlace;
		using engine::scene::PlanetPlace;

		constexpr double DEGREE = std::numbers::pi / 180.0;

		PlanetPlace operator+(const PlanetPlace &a, const PlanetPlace &b) {
			return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
		}
		PlanetPlace operator*(const PlanetPlace &a, double by) {
			return {a[0] * by, a[1] * by, a[2] * by};
		}
		double Dot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}
		PlanetPlace Cross(const PlanetPlace &a, const PlanetPlace &b) {
			return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
		}
		PlanetPlace Unit(const PlanetPlace &a) {
			return a * (1.0 / std::sqrt(std::max(Dot(a, a), 1.0e-300)));
		}
		double Mix(double a, double b, double share) {
			return a + (b - a) * share;
		}
		double Step(double from, double to, double at) {
			const double t = std::clamp((at - from) / (to - from), 0.0, 1.0);
			return t * t * (3.0 - 2.0 * t);
		}

		// Light, not what a screen is sent.
		using Colour = std::array<double, 3>;
		Colour Mix(const Colour &a, const Colour &b, double share) {
			return {Mix(a[0], b[0], share), Mix(a[1], b[1], share), Mix(a[2], b[2], share)};
		}
		std::byte Sent(double light) {
			const double shown = 1.0 - std::exp(-1.35 * std::max(light, 0.0));
			return std::byte(std::clamp(std::pow(shown, 1.0 / 2.2) * 255.0 + 0.5, 0.0, 255.0));
		}

		// What covers land, by how warm and how wet it is.
		Colour Cover(double warm, double damp, double steep) {
			const Colour sand{0.60, 0.45, 0.27}, steppe{0.36, 0.31, 0.15}, grass{0.17, 0.21, 0.07};
			const Colour wood{0.055, 0.105, 0.035}, jungle{0.025, 0.085, 0.02}, tundra{0.23, 0.21, 0.14};
			const Colour taiga{0.05, 0.075, 0.04}, stone{0.24, 0.21, 0.18}, ice{0.86, 0.90, 0.95};
			Colour colour = Mix(sand, steppe, Step(0.1, 0.26, damp));
			colour = Mix(colour, grass, Step(0.24, 0.42, damp));
			const Colour trees = Mix(taiga, Mix(wood, jungle, Step(17.0, 24.0, warm)), Step(1.0, 9.0, warm));
			colour = Mix(colour, trees, Step(0.4, 0.62, damp));
			colour = Mix(tundra, colour, Step(-6.0, 2.0, warm));
			colour = Mix(colour, stone, 0.85 * Step(0.35, 0.8, steep));
			return Mix(ice, colour, Step(-13.0, -7.0, warm + 3.0 * steep));
		}
		Colour Sea(double deep, double warm) {
			const Colour shallow{0.05, 0.22, 0.26}, shelf{0.018, 0.10, 0.16}, abyss{0.004, 0.018, 0.055};
			Colour colour = Mix(shallow, shelf, Step(0.0, 140.0, deep));
			colour = Mix(colour, abyss, Step(120.0, 4'500.0, deep));
			return Mix(Colour{0.80, 0.85, 0.90}, colour, Step(-12.0, -8.0, warm));
		}
		// From blue over white to red.
		Colour Scale(double share) {
			const Colour low{0.02, 0.08, 0.45}, middle{0.8, 0.8, 0.75}, high{0.55, 0.04, 0.02};
			return share < 0.5 ? Mix(low, middle, share * 2.0) : Mix(middle, high, share * 2.0 - 1.0);
		}

		double Warm(const PlanetMap &map, const PlanetPlace &way, double height) {
			const auto &about = map.About();
			return double(about.Temperature) - (way[1] * way[1] - 1.0 / 3.0) * 45.0 -
				   std::max(height - double(about.SeaLevel), 0.0) * 0.0065;
		}

		Colour LayerColour(
			const PlanetMap &map, const PlanetBakeLayers &layers, uint32_t at, Layer layer, bool sea
		) {
			const PlanetCell &cell = map.Cells()[at];
			switch (layer) {
			case Layer::Plates: {
				if (layers.Plate.empty()) return {};
				const auto hash = uint32_t(layers.Plate[at] + 1) * 2'654'435'761u;
				const Colour colour{
					0.1 + (hash >> 24) / 400.0,
					0.1 + (hash >> 16 & 255) / 400.0,
					0.1 + (hash >> 8 & 255) / 400.0
				};
				return colour * (sea ? 0.4 : 1.0);
			}
			case Layer::Age:
				if (layers.Age.empty()) return {};
				return Scale(1.0 - std::min(double(layers.Age[at]) / 220.0, 1.0)) * (sea ? 0.5 : 1.0);
			case Layer::Uplift:
				if (layers.Uplift.empty()) return {};
				return Scale(0.5 + std::clamp(double(layers.Uplift[at]) / 10'000.0, -0.5, 0.5));
			case Layer::Moisture:
				return Mix(Colour{0.6, 0.35, 0.1}, Colour{0.0, 0.15, 0.6}, cell.Moisture / 255.0);
			case Layer::Flow:
				return sea ? Colour{0.0, 0.02, 0.05}
						   : Mix(Colour{0.05, 0.05, 0.04},
								 Colour{0.4, 0.8, 1.0},
								 std::pow(cell.Flow / 170.0, 3.0));
			case Layer::Land:
				break;
			}
			return {};
		}
	}

	const char *Describe(Layer layer) {
		constexpr std::array<const char *, LAYERS.size()> NAMES{
			"land", "plates", "age", "uplift", "moisture", "flow"
		};
		return NAMES[size_t(layer)];
	}

	PlanetPlace WayAt(double latitude, double longitude) {
		const double ring = std::cos(latitude * DEGREE);
		return {
			ring * std::sin(longitude * DEGREE),
			std::sin(latitude * DEGREE),
			ring * std::cos(longitude * DEGREE)
		};
	}

	Picture DrawGlobe(
		const PlanetGround &ground,
		const PlanetBakeLayers &layers,
		const View &view,
		Layer layer,
		uint32_t side
	) {
		const PlanetMap &map = *ground.Map();
		Picture picture{side, side, std::vector<std::byte>(size_t(side) * side * 4)};
		const PlanetPlace out = WayAt(view.Latitude, view.Longitude);
		const PlanetPlace right = Unit(Cross(
			std::abs(out[1]) > 0.99 ? PlanetPlace{0.0, 0.0, out[1] > 0.0 ? -1.0 : 1.0}
									: PlanetPlace{0.0, 1.0, 0.0},
			out
		));
		const PlanetPlace up = Cross(out, right);
		// Radii from the middle to the eye, and the half of the picture at one from the eye.
		constexpr double EYE = 3.5;
		const double half = 1.03 / std::sqrt(EYE * EYE - 1.0);
		// Behind the eye, over its left shoulder, so that hills throw some shade.
		const PlanetPlace sun = Unit(out + right * -0.55 + up * 0.45);
		const auto &about = map.About();
		const double radius = double(about.Radius);
		// Rivers that a picture this small could show: those of a fixed share of the planet.
		const double large = 60.0 * std::pow(radius / 1.0e6, 2.0);
		constexpr int FINE = 2;
		engine::parallel::Jobs::For(
			side,
			4,
			[&](size_t begin, size_t end) {
				for (size_t row = begin; row < end; ++row)
					for (size_t column = 0; column < side; ++column) {
						Colour sum{};
						for (int part = 0; part < FINE * FINE; ++part) {
							const double x =
								((double(column) + (part % FINE + 0.5) / FINE) / side * 2.0 - 1.0) * half;
							const double y =
								(1.0 - (double(row) + (part / FINE + 0.5) / FINE) / side * 2.0) * half;
							const PlanetPlace ray = Unit(out * -1.0 + right * x + up * y);
							const double along = -EYE * Dot(ray, out), off = along * along - EYE * EYE + 1.0;
							if (off < 0.0) continue;
							const PlanetPlace way = Unit(out * EYE + ray * (along - std::sqrt(off)));
							const PlanetMapPlace place = map.At(way);
							const uint32_t at = map.CellAt(way);
							const PlanetCell &cell = map.Cells()[at];
							const bool sea = place.Height < double(about.SeaLevel) && place.Sea > 0.0;
							const bool lake = !sea && place.Lake > 0.0 && place.Height < place.Water;
							const double steep = std::sqrt(Dot(place.Slope, place.Slope));
							// Slopes are shown steeper than they are.
							const double shows = (sea ? 2.5 : 5.0) * std::sqrt(std::min(radius / 1.0e6, 6.0));
							const PlanetPlace normal =
								Unit(way + place.Slope * (lake || layer != Layer::Land ? 0.0 : -shows));
							double light = std::max(Dot(normal, sun), 0.0);
							Colour colour;
							if (layer != Layer::Land) {
								colour = LayerColour(map, layers, at, layer, sea);
								light = 0.6 + 0.4 * light;
							} else {
								const auto climate = ground.ClimateAt(way, place.Height);
								const double warm = double(climate.Temperature);
								if (sea || lake)
									colour = Sea(sea ? double(about.SeaLevel) - place.Height : 20.0, warm);
								else {
									colour = Cover(warm, double(climate.Moisture), steep * 2.0);
									const double flow = PlanetMap::FlowOf(cell.Flow);
									if (warm > -8.0)
										colour =
											Mix(colour,
												Colour{0.02, 0.09, 0.14},
												0.85 * Step(large, large * 5.0, flow));
								}
								if (sea) light = Mix(light, std::max(Dot(way, sun), 0.0), 0.5);
							}
							for (size_t channel = 0; channel < 3; ++channel)
								sum[channel] += colour[channel] * (light * 1.9 + 0.05) / (FINE * FINE);
						}
						std::byte *const pixel = &picture.Pixels[(row * side + column) * 4];
						for (size_t channel = 0; channel < 3; ++channel)
							pixel[channel] = Sent(sum[channel]);
						pixel[3] = std::byte{255};
					}
			},
			2
		);
		return picture;
	}

	std::string Outline(const PlanetMap &map) {
		constexpr size_t BELTS = 6;
		struct Belt {
			double All = 0.0, Land = 0.0, Ice = 0.0, Dry = 0.0, Wooded = 0.0;
		};
		std::array<Belt, BELTS> belts{};
		std::vector<std::pair<float, float>> heights;
		double land = 0.0;
		const double sea = double(map.About().SeaLevel);
		for (size_t at = 0; at < map.Cells().size(); ++at) {
			const PlanetCell &cell = map.Cells()[at];
			const PlanetPlace way = map.WayOf(at);
			// What the cell covers on the ball, by its tangents on its face.
			const double out = std::max({std::abs(way[0]), std::abs(way[1]), std::abs(way[2])});
			double area = out * out * out;
			for (const double part : way)
				area *= 1.0 + part * part / (out * out);
			area *= 0.5;
			const double latitude = std::asin(std::min(std::abs(way[1]), 1.0)) / DEGREE;
			Belt &belt = belts[std::min(size_t(latitude / 15.0), BELTS - 1)];
			belt.All += area;
			if (cell.Water == PlanetCell::SEA) continue;
			const double height = map.HeightOf(cell), warm = Warm(map, way, height);
			const double damp = cell.Moisture / 255.0;
			belt.Land += area, land += area;
			(warm < -8.0   ? belt.Ice
			 : damp < 0.22 ? belt.Dry
						   : belt.Wooded) += warm < -8.0 || damp < 0.22 || damp > 0.5 ? area : 0.0;
			heights.emplace_back(float(height - sea), float(area));
		}
		std::ranges::sort(heights);
		std::string text = "land lies at";
		std::array<char, 160> line{};
		double sum = 0.0;
		size_t next = 0;
		constexpr std::array<double, 5> PARTS{0.1, 0.5, 0.75, 0.9, 0.99};
		for (const auto &[height, area] : heights) {
			sum += double(area);
			while (next < PARTS.size() && sum >= PARTS[next] * land) {
				std::snprintf(
					line.data(), line.size(), " %.0f m (%.0f %%)", double(height), PARTS[next] * 100.0
				);
				text += line.data(), ++next;
			}
		}
		text += "\n";
		for (size_t index = 0; index < BELTS; ++index) {
			const Belt &belt = belts[index];
			const double whole = std::max(belt.Land, 1.0e-9) / 100.0;
			std::snprintf(
				line.data(),
				line.size(),
				"%2zu to %2zu degrees: land %3.0f %%, of it ice %3.0f, dry %3.0f, wooded %3.0f\n",
				index * 15,
				index * 15 + 15,
				belt.Land / belt.All * 100.0,
				belt.Ice / whole,
				belt.Dry / whole,
				belt.Wooded / whole
			);
			text += line.data();
		}
		return text;
	}

	std::vector<Stop> Tour(const PlanetMap &map) {
		enum { Summit, Cliff, Beach, Lake, Desert, River, KINDS };
		constexpr std::array<const char *, KINDS> NAMES{
			"summit", "cliff", "beach", "lake", "desert", "river"
		};
		struct Best {
			double Score = 0.0;
			uint32_t Cell = 0;
		};
		std::array<Best, KINDS> best{};
		const auto offer = [&](int kind, double score, uint32_t cell) {
			if (score > best[size_t(kind)].Score) best[size_t(kind)] = {score, cell};
		};
		const uint32_t side = map.About().Side;
		const double sea = double(map.About().SeaLevel);
		for (uint32_t at = 0; at < map.Cells().size(); ++at) {
			const PlanetCell &cell = map.Cells()[at];
			if (cell.IsSea()) continue;
			const double height = map.HeightOf(cell);
			const PlanetPlace way = map.WayOf(at);
			// Not under the ice, but for the summit.
			offer(Summit, height - sea, at);
			if (std::abs(way[1]) > 0.75) continue;
			if (cell.IsLake()) {
				offer(Lake, map.WaterOf(cell) - height, at);
				continue;
			}
			offer(River, PlanetMap::FlowOf(cell.Flow), at);
			double tallest = height, lowest = height;
			bool shore = false;
			for (uint32_t to = 0; to < 8; ++to) {
				const uint32_t beside = PlanetMap::Beside(side, at, to);
				if (beside == PlanetMap::NO_CELL) continue;
				shore |= map.Cells()[beside].IsSea();
				if (map.Cells()[beside].IsSea()) continue;
				tallest = std::max(tallest, map.HeightOf(map.Cells()[beside]));
				lowest = std::min(lowest, map.HeightOf(map.Cells()[beside]));
			}
			const double level = 1.0 / (1.0 + tallest - lowest);
			if (shore) {
				offer(Cliff, (tallest - sea) * (1.0 + (cell.Way >> 4) / 15.0), at);
				offer(Beach, level * (cell.Moisture + 1.0), at);
			} else if (height > sea + 40.0)
				offer(Desert, level * (255.0 - 2.0 * cell.Moisture) * (16.0 - (cell.Way >> 4)), at);
		}
		std::vector<Stop> stops;
		const double cell = 0.5 * std::numbers::pi / side;
		for (size_t kind = 0; kind < best.size(); ++kind) {
			if (!(best[kind].Score > 0.0)) continue;
			const PlanetPlace way = map.WayOf(best[kind].Cell);
			const PlanetPlace east = Unit(Cross(
				std::abs(way[1]) > 0.9999 ? PlanetPlace{0.0, 0.0, 1.0} : PlanetPlace{0.0, 1.0, 0.0}, way
			));
			const PlanetPlace north = Cross(way, east);
			// From where the ground is lowest round it, so the place itself is in view.
			for (const bool far : {false, true}) {
				double lowest = 1.0e30, turn = 0.0;
				const double off = cell * (far ? 9.0 : 3.0);
				for (int part = 0; part < 16; ++part) {
					const double angle = part * std::numbers::pi / 8.0;
					const double height =
						map.HeightAt(Unit(way + (north * std::cos(angle) + east * std::sin(angle)) * off));
					if (height < lowest) lowest = height, turn = angle;
				}
				const PlanetPlace eye = Unit(way + (north * std::cos(turn) + east * std::sin(turn)) * off);
				const PlanetPlace eyeEast = Unit(Cross({0.0, 1.0, 0.0}, eye)), eyeNorth = Cross(eye, eyeEast);
				Flight flight;
				flight.Latitude = std::asin(std::clamp(eye[1], -1.0, 1.0)) / DEGREE;
				flight.Longitude = std::atan2(eye[0], eye[2]) / DEGREE;
				flight.Heading = std::atan2(Dot(way, eyeEast), Dot(way, eyeNorth)) / DEGREE;
				flight.Up = far ? 10'000.0 : 100.0;
				flight.Pitch = far ? 25.0 : 4.0;
				stops.push_back({std::string(NAMES[kind]) + (far ? "-far" : "-near"), flight});
			}
		}
		return stops;
	}

	Picture DrawFlight(const PlanetGround &ground, const Flight &flight, uint32_t width, uint32_t height) {
		Picture picture{width, height, std::vector<std::byte>(size_t(width) * height * 4)};
		const double radius = double(ground.Planet().Radius), sea = double(ground.Planet().SeaLevel);
		const bool wet = ground.Planet().HasSea;
		const PlanetPlace out = WayAt(flight.Latitude, flight.Longitude);
		const PlanetPlace east = Unit(
			Cross(std::abs(out[1]) > 0.9999 ? PlanetPlace{0.0, 0.0, 1.0} : PlanetPlace{0.0, 1.0, 0.0}, out)
		);
		const PlanetPlace north = Cross(out, east);
		const double turn = flight.Heading * DEGREE, pitch = flight.Pitch * DEGREE;
		const PlanetPlace level = north * std::cos(turn) + east * std::sin(turn);
		const PlanetPlace right = east * std::cos(turn) + north * -std::sin(turn);
		const PlanetPlace ahead = level * std::cos(pitch) + out * -std::sin(pitch);
		const PlanetPlace over = Cross(right, ahead);
		// How high the water of a lake stands at a place whose ground is `land`, or of the sea.
		const auto waterAt = [&](const PlanetPlace &way, double land) {
			double level = wet ? sea : -1.0e9;
			if (ground.Map() != nullptr)
				if (const PlanetMapPlace place = ground.Map()->At(way);
					place.Lake > 0.1 && place.Water > land)
					level = std::max(level, place.Water);
			return level;
		};
		const double land0 = ground.HeightAt(out), under = std::max(land0, waterAt(out, land0));
		const double eye = radius + under + flight.Up;
		const PlanetPlace from = out * eye;
		const PlanetPlace sun = Unit(
			right * (-std::cos(flight.Sun * DEGREE)) + level * 0.25 + out * std::sin(flight.Sun * DEGREE)
		);
		const double half = std::tan(0.5 * flight.FieldOfView * DEGREE);
		const double top = ground.Highest(), bottom = std::min(ground.Lowest(), 0.0);
		const double pixelWide = 2.0 * half / height;
		// Metres over the ground, or over the water.
		const auto above = [&](const PlanetPlace &at, double &land, double &tall) {
			const double length = std::sqrt(Dot(at, at));
			tall = length - radius;
			const PlanetPlace way = at * (1.0 / length);
			land = ground.HeightAt(way);
			return tall - std::max(land, waterAt(way, land));
		};
		engine::parallel::Jobs::For(
			height,
			1,
			[&](size_t begin, size_t end) {
				for (size_t row = begin; row < end; ++row)
					for (size_t column = 0; column < width; ++column) {
						const double x = (2.0 * (double(column) + 0.5) / width - 1.0) * half * width / height;
						const double y = (1.0 - 2.0 * (double(row) + 0.5) / height) * half;
						const PlanetPlace ray = Unit(ahead + right * x + over * y);
						// Only between the highest land and the deepest floor.
						const double along = -Dot(from, ray), square = Dot(from, from);
						const auto cross = [&](double shell, double &first, double &last) {
							const double off = along * along - square + shell * shell;
							if (off < 0.0) return false;
							first = along - std::sqrt(off), last = along + std::sqrt(off);
							return last > 0.0;
						};
						double first = 0.0, last = 0.0, inner = 0.0, back = 0.0;
						bool hit = false;
						double at = 0.0, land = 0.0, tall = 0.0;
						if (cross(radius + top, first, last)) {
							if (cross(radius + (wet ? std::max(bottom, sea) : bottom) - 1.0, inner, back) &&
								inner > 0.0)
								last = inner;
							at = std::max(first, flight.Up * 0.02);
							double before = at, gap = 0.0;
							for (int step = 0; step < 900 && at < last; ++step) {
								gap = above(from + ray * at, land, tall);
								if (gap < 0.0) {
									hit = true;
									break;
								}
								before = at;
								at += std::max(gap * 0.4, at * pixelWide * 0.7);
							}
							if (hit)
								for (int step = 0; step < 14; ++step) {
									const double middle = 0.5 * (before + at);
									(above(from + ray * middle, land, tall) < 0.0 ? at : before) = middle;
								}
							if (!hit && inner > 0.0 && last == inner) hit = true, at = inner;
						}
						const double shine = std::max(Dot(ray, sun), 0.0);
						const PlanetPlace flat = Unit(from + ray * std::max(along, 0.0));
						const double rise = std::max(Dot(ray, flat), 0.0);
						const double air = std::exp(-flight.Up / 9'000.0);
						Colour sky =
							Mix(Colour{0.42, 0.55, 0.72}, Colour{0.08, 0.2, 0.5}, std::sqrt(rise)) * air;
						sky = sky + Colour{0.5, 0.38, 0.22} * (0.5 * std::pow(shine, 12.0) * air);
						Colour colour = sky;
						if (hit) {
							const PlanetPlace place = from + ray * at;
							const PlanetPlace way = Unit(place);
							const double metres = std::max(at * pixelWide, 0.05);
							const PlanetPlace side = Unit(Cross(way, ray)), on = Cross(side, way);
							const double here = ground.HeightAt(way);
							const double toSide =
								(ground.HeightAt(Unit(way * radius + side * metres)) - here) / metres;
							const double toOn =
								(ground.HeightAt(Unit(way * radius + on * metres)) - here) / metres;
							const double steep = std::sqrt(toSide * toSide + toOn * toOn);
							PlanetPlace normal = Unit(way + side * -toSide + on * -toOn);
							const double level = waterAt(way, here);
							const bool water = here < level;
							const auto climate = ground.ClimateAt(way, std::max(here, sea));
							Colour cover;
							if (water) {
								cover = Sea(level - here, double(climate.Temperature));
								normal = way;
							} else {
								cover = Cover(double(climate.Temperature), double(climate.Moisture), steep);
								const double beach =
									(1.0 - Step(2.0, 7.0, here - sea)) * (1.0 - Step(0.15, 0.35, steep));
								if (wet) cover = Mix(cover, Colour{0.55, 0.47, 0.33}, beach);
							}
							double light = std::max(Dot(normal, sun), 0.0);
							// Its shadow, by some steps towards the sun.
							double reach = 8.0 * metres;
							const PlanetPlace start =
								way * (radius + std::max(here, wet ? sea : here) + 1.5 * metres);
							for (int step = 0; step < 40 && light > 0.0; ++step) {
								double ground0 = 0.0, tall0 = 0.0;
								if (above(start + sun * reach, ground0, tall0) < 0.0) light = 0.0;
								if (tall0 > top) break;
								reach *= 1.28;
							}
							if (water) light = std::max(Dot(way, sun), 0.0);
							colour = Colour{
								cover[0] * (light * 2.1 + 0.16),
								cover[1] * (light * 1.95 + 0.20),
								cover[2] * (light * 1.7 + 0.28)
							};
							// Air between, thinner higher up.
							const double thick = at / (36'000.0 * (1.0 + flight.Up / 5'000.0));
							colour =
								Mix(Colour{0.40, 0.52, 0.68} * (0.4 + 0.6 * air), colour, std::exp(-thick));
						}
						std::byte *const pixel = &picture.Pixels[(row * width + column) * 4];
						for (size_t channel = 0; channel < 3; ++channel)
							pixel[channel] = Sent(colour[channel]);
						pixel[3] = std::byte{255};
					}
			},
			2
		);
		return picture;
	}
}
