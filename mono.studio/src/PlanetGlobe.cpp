#include "PlanetGlobe.hpp"

#include <engine/parallel/Jobs.hpp>
#include <engine/scene/planets/PlanetFaces.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace studio {
	using engine::parallel::Jobs;
	using engine::scene::PLANET_BIOMES;
	using engine::scene::PlanetBakeLayers;
	using engine::scene::PlanetCell;
	using engine::scene::PlanetFacePlace;
	using engine::scene::PlanetGround;
	using engine::scene::PlanetMap;
	using engine::scene::PlanetMapPlace;
	using engine::scene::PlanetPlace;

	namespace {
		// Radii from the middle to the eye.
		constexpr double EYE = 3.5;
		// A lean of one is drawn as this many metres up for a metre along, on a planet of 1,000 km.
		constexpr double STEEPEST = 0.08;

		struct Ink {
			float R = 0.0f, G = 0.0f, B = 0.0f;
		};
		Ink Mix(const Ink &a, const Ink &b, float share) {
			return {a.R + (b.R - a.R) * share, a.G + (b.G - a.G) * share, a.B + (b.B - a.B) * share};
		}
		float Share(float from, float to, float at) {
			return std::clamp((at - from) / (to - from), 0.0f, 1.0f);
		}
		Ink InkOf(uint32_t colour) {
			return {float(colour & 255), float(colour >> 8 & 255), float(colour >> 16 & 255)};
		}

		double Dot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}
		PlanetPlace Unit(const PlanetPlace &a) {
			const double by = 1.0 / std::sqrt(std::max(Dot(a, a), 1.0e-300));
			return {a[0] * by, a[1] * by, a[2] * by};
		}

		size_t SquareOf(uint32_t side, const PlanetPlace &way) {
			const PlanetFacePlace place = engine::scene::PlanetFaceAt(way);
			const auto step = [side](double share) {
				return std::min(uint32_t(std::max(share * side, 0.0)), side - 1);
			};
			return (size_t(place.Face) * side + step(place.Down)) * side + step(place.Across);
		}
		PlanetPlace WayThrough(uint32_t face, double across, double down) {
			return engine::scene::PlanetWayAt({face, across, down});
		}

		// From the eye through a point of the picture, -1 to 1, to the ball, or none.
		struct Sight {
			PlanetPlace Out, Right, Up;
			double Half;

			explicit Sight(const GlobeView &view) {
				const double orbit = double(view.Orbit), tip = double(view.Tip);
				Out = {std::sin(orbit) * std::cos(tip), std::sin(tip), std::cos(orbit) * std::cos(tip)};
				Right = {std::cos(orbit), 0.0, -std::sin(orbit)};
				Up = {-std::sin(orbit) * std::sin(tip), std::cos(tip), -std::cos(orbit) * std::sin(tip)};
				Half = 1.03 / std::sqrt(EYE * EYE - 1.0) / std::max(double(view.Near), 0.05);
			}
			std::optional<PlanetPlace> Hit(double x, double y) const {
				PlanetPlace ray;
				for (size_t axis = 0; axis < 3; ++axis)
					ray[axis] = Right[axis] * x * Half + Up[axis] * y * Half - Out[axis];
				ray = Unit(ray);
				const double along = -EYE * Dot(ray, Out), under = along * along - EYE * EYE + 1.0;
				if (under < 0.0) return std::nullopt;
				const double far = along - std::sqrt(under);
				return Unit(
					{Out[0] * EYE + ray[0] * far, Out[1] * EYE + ray[1] * far, Out[2] * EYE + ray[2] * far}
				);
			}
		};

		Ink HeightInk(const PlanetGlobe &globe, const GlobeCell &cell) {
			const float over = cell.Height - globe.SeaLevel;
			if (cell.Sea) {
				const float deep = std::max(globe.SeaLevel - globe.Lowest, 1.0f);
				const float share = std::sqrt(std::clamp(-over / deep, 0.0f, 1.0f));
				return Mix({96, 152, 176}, {10, 24, 58}, share);
			}
			if (cell.Lake) return {70, 130, 160};
			constexpr std::array<std::pair<float, Ink>, 6> STEPS{{
				{0.0f, {74, 106, 62}},
				{0.06f, {112, 128, 74}},
				{0.18f, {166, 150, 98}},
				{0.4f, {138, 104, 76}},
				{0.7f, {150, 144, 140}},
				{1.0f, {244, 246, 248}},
			}};
			const float at = std::clamp(over / std::max(globe.Highest - globe.SeaLevel, 1.0f), 0.0f, 1.0f);
			for (size_t step = 1; step < STEPS.size(); ++step)
				if (at <= STEPS[step].first)
					return Mix(
						STEPS[step - 1].second,
						STEPS[step].second,
						Share(STEPS[step - 1].first, STEPS[step].first, at)
					);
			return STEPS.back().second;
		}

		// Cold is blue and warm is red where it is dry, and both go to green where it is wet.
		Ink ClimateInk(const GlobeCell &cell) {
			const float warm = Share(-25.0f, 30.0f, cell.Temperature), wet = float(cell.Moisture) / 255.0f;
			const Ink dry = warm < 0.5f ? Mix({190, 208, 232}, {206, 196, 160}, warm * 2.0f)
										: Mix({206, 196, 160}, {214, 128, 60}, warm * 2.0f - 1.0f);
			const Ink damp = warm < 0.5f ? Mix({96, 130, 190}, {52, 124, 96}, warm * 2.0f)
										 : Mix({52, 124, 96}, {16, 92, 40}, warm * 2.0f - 1.0f);
			return Mix(dry, damp, wet);
		}

		Ink CellInk(const PlanetGlobe &globe, const GlobeCell &cell, GlobeLayer layer) {
			const Ink sea{22, 34, 52};
			switch (layer) {
			case GlobeLayer::Height:
				return HeightInk(globe, cell);
			case GlobeLayer::Plates: {
				if (cell.Plate == GlobeCell::NONE) return {60, 60, 64};
				const uint32_t hash = uint32_t(cell.Plate + 1) * 2'654'435'761u;
				const Ink ink{
					70.0f + float(hash >> 24) * 0.7f,
					70.0f + float(hash >> 16 & 255) * 0.7f,
					70.0f + float(hash >> 8 & 255) * 0.7f
				};
				return cell.Sea ? Mix(ink, {0, 0, 0}, 0.6f) : ink;
			}
			case GlobeLayer::Climate:
				return cell.Sea ? Mix(ClimateInk(cell), sea, 0.8f) : ClimateInk(cell);
			case GlobeLayer::Biomes:
				if (cell.Biome < PLANET_BIOMES) return InkOf(BiomeColour(cell.Biome));
				return cell.Lake ? Ink{60, 104, 150} : sea;
			case GlobeLayer::Flow: {
				if (cell.Sea) return sea;
				if (cell.Lake) return {60, 120, 190};
				// A brook of 1 cubic metre a second is dark and the largest rivers are white.
				const float share =
					Share(0.0f, 14.0f, std::log2(float(PlanetMap::FlowOf(cell.Flow)) + 0.01f));
				return share < 0.6f ? Mix({38, 38, 34}, {58, 140, 214}, share / 0.6f)
									: Mix({58, 140, 214}, {236, 248, 255}, (share - 0.6f) / 0.4f);
			}
			}
			return {};
		}
	}

	const char *Describe(GlobeLayer layer) {
		constexpr std::array<const char *, GLOBE_LAYERS.size()> NAMES{
			"Height", "Plates", "Climate", "Biomes", "Flow"
		};
		return NAMES[size_t(layer)];
	}

	uint32_t BiomeColour(size_t biome) {
		// In the order of `PlanetBiome`.
		constexpr std::array<std::array<uint8_t, 3>, PLANET_BIOMES> COLOURS{{
			{236, 242, 248}, // Ice
			{150, 160, 150}, // Tundra
			{44, 92, 84},	 // BorealForest
			{176, 172, 132}, // ColdSteppe
			{78, 134, 62},	 // TemperateForest
			{30, 112, 82},	 // TemperateRainForest
			{140, 182, 86},	 // Meadow
			{160, 128, 84},	 // DryScrub
			{232, 200, 132}, // Desert
			{206, 176, 66},	 // Savanna
			{122, 130, 38},	 // DryTropicalForest
			{16, 84, 30},	 // RainForest
			{84, 110, 128},	 // Wetland
			{104, 200, 176}, // TropicalShore
		}};
		const auto &colour = COLOURS[std::min(biome, COLOURS.size() - 1)];
		return uint32_t(colour[0]) | uint32_t(colour[1]) << 8 | uint32_t(colour[2]) << 16 | 0xff000000u;
	}

	uint32_t CellColour(const PlanetGlobe &globe, const GlobeCell &cell, GlobeLayer layer) {
		const Ink ink = CellInk(globe, cell, layer);
		return uint32_t(ink.R) | uint32_t(ink.G) << 8 | uint32_t(ink.B) << 16 | 0xff000000u;
	}

	const GlobeCell &PlanetGlobe::At(const PlanetPlace &way) const {
		return Cells[SquareOf(Side, way)];
	}

	std::shared_ptr<const PlanetGlobe> MakeGlobe(
		const PlanetGround &ground,
		const PlanetBakeLayers &layers,
		uint32_t side,
		const std::atomic<bool> *stop
	) {
		const PlanetMap *const map = ground.Map();
		const auto &numbers = ground.Planet();
		const auto stopped = [&] { return stop != nullptr && stop->load(std::memory_order_relaxed); };
		auto globe = std::make_shared<PlanetGlobe>();
		if (map != nullptr) side = std::min(side, map->About().Side);
		globe->Side = side = std::clamp(side, 8u, 2048u);
		globe->Radius = numbers.Radius;
		globe->SeaLevel = numbers.SeaLevel;
		globe->HasFlow = map != nullptr;
		globe->HasPlates = map != nullptr && layers.Plate.size() == map->Cells().size();
		globe->Cells.resize(size_t(side) * side * 6);
		// How many cells of the map a square is wide, for what must not be missed between two looks.
		const uint32_t each = map != nullptr ? std::max(map->About().Side / side, 1u) : 1;
		const double lean =
			1.0 / (STEEPEST * std::sqrt(std::clamp(1.0e6 / double(numbers.Radius), 0.2, 100.0)));

		struct Sum {
			double All = 0.0, Land = 0.0;
			std::array<double, PLANET_BIOMES> Biomes{};
			float Lowest = 1.0e9f, Highest = -1.0e9f;
		};
		// A row's own, so that the sums do not depend on who takes which row.
		std::vector<Sum> sums(size_t(side) * 6);
		Jobs::For(
			sums.size(),
			4,
			[&](size_t begin, size_t end) {
				for (size_t row = begin; row < end && !stopped(); ++row) {
					const auto face = uint32_t(row / side);
					const size_t line = row % side;
					Sum &sum = sums[row];
					for (uint32_t column = 0; column < side; ++column) {
						const double across = (column + 0.5) / side, down = (double(line) + 0.5) / side;
						const PlanetPlace way = WayThrough(face, across, down);
						GlobeCell &cell = globe->Cells[row * side + column];
						PlanetPlace slope{};
						if (map != nullptr) {
							const PlanetMapPlace place = map->At(way);
							const size_t middle = map->CellAt(way);
							cell.Height = float(place.Height);
							cell.Sea =
								numbers.HasSea && place.Sea > 0.0 && place.Height < double(numbers.SeaLevel);
							cell.Lake = !cell.Sea && place.Lake > 0.0 && place.Height < place.Water;
							slope = place.Slope;
							if (globe->HasPlates) cell.Plate = layers.Plate[middle];
							for (uint32_t part = 0; part < each * each; ++part)
								cell.Flow = std::max(
									cell.Flow,
									map->Cells()[map->CellAt(WayThrough(
													 face,
													 (column + (part % each + 0.5) / each) / side,
													 (double(line) + (part / each + 0.5) / each) / side
												 ))]
										.Flow
								);
						} else {
							cell.Height = float(ground.HeightAt(way, double(numbers.Radius) / side));
							cell.Sea = numbers.HasSea && cell.Height < numbers.SeaLevel;
							// A ball of noise tells no slope, so two looks beside this one do.
							const double step = 0.5 / side;
							const PlanetPlace right = WayThrough(face, across + step, down),
											  below = WayThrough(face, across, down + step);
							for (const PlanetPlace &beside : {right, below}) {
								const PlanetPlace to{
									beside[0] - way[0], beside[1] - way[1], beside[2] - way[2]
								};
								const double long2 = Dot(to, to) * double(numbers.Radius);
								const double rise = (ground.HeightAt(beside, double(numbers.Radius) / side) -
													 double(cell.Height)) /
													std::max(long2, 1.0e-9);
								for (size_t axis = 0; axis < 3; ++axis)
									slope[axis] += to[axis] * rise;
							}
						}
						const auto site = engine::scene::PlanetSiteAt(ground, way, double(cell.Height));
						cell.Temperature = site.Climate.Temperature;
						cell.Moisture =
							uint8_t(std::clamp(site.Climate.Moisture, 0.0f, 1.0f) * 255.0f + 0.5f);
						const bool land = !cell.Sea && !cell.Lake;
						if (land) {
							const auto shares = engine::scene::PlanetBiomesOf(site.Climate, site.FromWater);
							cell.Biome = uint8_t(std::ranges::max_element(shares) - shares.begin());
						}
						for (size_t axis = 0; axis < 3; ++axis)
							cell.Lean[axis] = int8_t(std::clamp(slope[axis] * lean, -1.0, 1.0) * 127.0);

						const double area = engine::scene::PlanetAreaAt({face, across, down});
						sum.All += area;
						sum.Lowest = std::min(sum.Lowest, cell.Height);
						sum.Highest = std::max(sum.Highest, cell.Height);
						if (!cell.Sea) sum.Land += area;
						if (land) sum.Biomes[cell.Biome] += area;
					}
				}
			},
			8
		);
		if (stopped()) return nullptr;
		Sum all;
		for (const Sum &sum : sums) {
			all.All += sum.All, all.Land += sum.Land;
			all.Lowest = std::min(all.Lowest, sum.Lowest);
			all.Highest = std::max(all.Highest, sum.Highest);
			for (size_t biome = 0; biome < PLANET_BIOMES; ++biome)
				all.Biomes[biome] += sum.Biomes[biome];
		}
		globe->Lowest = all.Lowest, globe->Highest = all.Highest;
		globe->LandShare = float(all.Land / all.All);
		double dry = 0.0;
		for (const double biome : all.Biomes)
			dry += biome;
		for (size_t biome = 0; biome < PLANET_BIOMES; ++biome)
			globe->BiomeShares[biome] = float(all.Biomes[biome] / std::max(dry, 1.0e-12));
		return globe;
	}

	void DrawGlobe(
		const PlanetGlobe &globe,
		const GlobeView &view,
		GlobeLayer layer,
		uint32_t side,
		bool fine,
		std::span<std::byte> pixels
	) {
		if (globe.Cells.empty() || pixels.size() < size_t(side) * side * 4) return;
		const Sight sight(view);
		// Over the eye's left shoulder, so that hills throw some shade.
		PlanetPlace sun;
		for (size_t axis = 0; axis < 3; ++axis)
			sun[axis] = sight.Out[axis] - sight.Right[axis] * 0.55 + sight.Up[axis] * 0.45;
		sun = Unit(sun);
		const int looks = fine ? 2 : 1;
		const bool relief = layer == GlobeLayer::Height;
		Jobs::For(
			side,
			8,
			[&](size_t begin, size_t end) {
				for (size_t row = begin; row < end; ++row)
					for (uint32_t column = 0; column < side; ++column) {
						Ink sum;
						int hits = 0;
						for (int part = 0; part < looks * looks; ++part) {
							const double x = (column + (part % looks + 0.5) / looks) / side * 2.0 - 1.0,
										 y = 1.0 - (double(row) + (part / looks + 0.5) / looks) / side * 2.0;
							const auto way = sight.Hit(x, y);
							if (!way) continue;
							++hits;
							const GlobeCell &cell = globe.At(*way);
							const double shows = cell.Lake ? 0.0 : cell.Sea ? 0.35 : relief ? 1.0 : 0.6;
							PlanetPlace up = *way;
							for (size_t axis = 0; axis < 3; ++axis)
								up[axis] -= cell.Lean[axis] / 127.0 * shows;
							// Colours have to be told apart on every side, so the ball is lit softly.
							const double light = 0.42 + 0.62 * std::max(Dot(Unit(up), sun), 0.0);
							const Ink ink = CellInk(globe, cell, layer);
							sum.R += ink.R * float(light), sum.G += ink.G * float(light),
								sum.B += ink.B * float(light);
						}
						std::byte *const pixel = &pixels[(row * side + column) * 4];
						const float by = hits > 0 ? 1.0f / float(hits) : 0.0f;
						const auto sent = [](float value) {
							return std::byte(uint8_t(std::clamp(value + 0.5f, 0.0f, 255.0f)));
						};
						pixel[0] = sent(sum.R * by), pixel[1] = sent(sum.G * by), pixel[2] = sent(sum.B * by);
						pixel[3] = sent(255.0f * float(hits) / float(looks * looks));
					}
			},
			16
		);
	}

	std::optional<PlanetPlace> GlobePlaceAt(const GlobeView &view, float x, float y) {
		return Sight(view).Hit(double(x) * 2.0 - 1.0, 1.0 - double(y) * 2.0);
	}

	std::string DescribePlace(const PlanetGlobe &globe, const PlanetPlace &way) {
		constexpr double DEGREES = 180.0 / std::numbers::pi;
		const double latitude = std::asin(std::clamp(way[1], -1.0, 1.0)) * DEGREES,
					 longitude = std::atan2(way[0], way[2]) * DEGREES;
		const GlobeCell &cell = globe.At(way);
		std::array<char, 160> text{};
		const std::string_view what = cell.Biome < PLANET_BIOMES
										  ? engine::scene::PlanetBiomeTable()[cell.Biome].Name
									  : cell.Lake ? std::string_view("lake")
												  : std::string_view("sea");
		int length = std::snprintf(
			text.data(),
			text.size(),
			"%.1f %c %.1f %c  %.0f m  %.0f C  %.*s",
			std::abs(latitude),
			latitude < 0.0 ? 'S' : 'N',
			std::abs(longitude),
			longitude < 0.0 ? 'W' : 'E',
			double(cell.Height),
			double(cell.Temperature),
			int(what.size()),
			what.data()
		);
		const double flow = globe.HasFlow && cell.Biome < PLANET_BIOMES ? PlanetMap::FlowOf(cell.Flow) : 0.0;
		if (flow >= 1.0 && length > 0 && size_t(length) < text.size())
			(void)std::snprintf(
				text.data() + length, text.size() - size_t(length), "  river %.0f m3/s", flow
			);
		return text.data();
	}
}
