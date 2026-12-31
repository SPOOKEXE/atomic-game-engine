// The rivers of a round body laid out in a window: they are where their beds are, none that can be
// seen is left out, and those that meet say so.

#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/RoundRivers.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

TEST_SUITE_ID("engine.water.roundrivers")
TEST_DEPENDS("engine.water.riverchannels")
TEST_DEPENDS("engine.scene.planetrivers")

using namespace engine;
using namespace engine::water;
using scene::PlanetPlace;
using scene::PlanetRivers;

namespace {
	double Dot(const PlanetPlace &a, const PlanetPlace &b) {
		return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	}
}

TEST_CASE("The rivers near a place of a planet are laid out over their beds", "[water][planets][rivers]") {
	scene::TerrainPlanet recipe;
	recipe.Seed = 7, recipe.Radius = 400'000.0f, recipe.Age = 60.0f, recipe.Plates = 12;
	scene::PlanetBakeOptions options;
	options.Side = 128, options.Samples = 4'000;
	RoundWater::Ball ball;
	ball.Radius = double(recipe.Radius);
	ball.HasSea = true;
	ball.Land = scene::PlanetGround::Make(recipe, scene::BakePlanet(recipe, options));
	const PlanetRivers &rivers = *ball.Land->AllRivers();

	size_t sections = 0, beside = 0, high = 0, wrong = 0, meetings = 0, seen = 0, lost = 0, unpainted = 0;
	size_t same = 0;
	double off = 0.0, pattern = 0.0;
	float apart = 0.0f, brownest = 0.0f, clearest = 1.0f;
	for (uint32_t from = 100; from < rivers.Nodes().size(); from += rivers.Nodes().size() / 9) {
		const PlanetPlace up = rivers.Nodes()[from].Way;
		const RiverWindow window = LayRivers(ball, up, 12'000.0);
		REQUIRE(window.Channels != nullptr);
		// There and back.
		const std::array<double, 2> there = window.To(window.WayAt(3'000.0, -4'000.0));
		CHECK(std::hypot(there[0] - 3'000.0, there[1] + 4'000.0) < 1.0e-6);
		CHECK(std::abs(Dot(window.AxisX, window.AxisZ)) + std::abs(Dot(window.AxisX, up)) < 1.0e-12);

		const RiverChannels &channels = *window.Channels;
		for (size_t piece = 0; piece < channels.Pieces().size(); ++piece)
			for (const ChannelSection &section : channels.SectionsOf(piece)) {
				const core::Vector3 at = channels.Pieces()[piece].Place + section.Centre;
				if (std::hypot(at.X, at.Z) > window.Reach) continue;
				const PlanetPlace way = window.WayAt(at.X, at.Z);
				scene::PlanetRiver river;
				const scene::PlanetLake lake = ball.Land->LakeAt(way);
				// Under still water it goes on for a little.
				if (at.Y < 0.0f || (lake.Share > 0.0f && at.Y < float(lake.Level) + 0.03f)) continue;
				++sections;
				if (!ball.Land->RiverAt(way, 50.0, river)) {
					++beside;
					continue;
				}
				// The end of one lies in the water of the larger one.
				if (river.Half > 1.05 * double(section.HalfWidth)) continue;
				// Where a bend is sharp for its cell of the map the bed itself is that far off its middle.
				const double aside = river.Away + river.Half;
				off = std::max(off, aside);
				beside += aside > 0.3 * river.Half + 1.5 ? 1 : 0;
				// Its points are 300 m apart here, and two metres further down the river between them is no
				// fault. Where it falls that is one of height.
				const double steep =
					std::abs(double(section.Along.Y)) /
					std::max(std::hypot(double(section.Along.X), double(section.Along.Z)), 0.01);
				high += std::abs(double(at.Y) - river.Surface) > 0.1 + 2.0 * steep ? 1 : 0;
				wrong += double(section.HalfWidth) < river.Half - 0.05 ? 1 : 0;
			}
		for (const RiverStretch &stretch : channels.Stretches())
			meetings += stretch.Into != RiverStretch::NOWHERE ? 1 : 0;

		// The next window has the same water at the same place, with all that lies on it.
		const PlanetPlace ahead = window.WayAt(3'000.0, 1'500.0);
		const RiverWindow after = LayRivers(ball, ahead, 12'000.0, RiverDetail::Channels, &window);
		if (after.Channels != nullptr) {
			for (const auto &[x, z] : {std::array{0.0, 0.0}, {300.0, 0.0}, {-200.0, 500.0}}) {
				const PlanetPlace way = after.WayAt(x, z);
				const std::array<double, 2> old = window.To(way);
				for (size_t side = 0; side < 2; ++side) {
					const double moved =
						(side == 0 ? x : z) + after.Pattern[side] - old[side] - window.Pattern[side];
					pattern = std::max(pattern, std::abs(std::remainder(moved, 16'384.0)));
				}
			}
			const auto sections = [&](const RiverWindow &of, const auto &with) {
				for (size_t piece = 0; piece < of.Channels->Pieces().size(); ++piece)
					for (const ChannelSection &section : of.Channels->SectionsOf(piece)) {
						const core::Vector3 at = of.Channels->Pieces()[piece].Place + section.Centre;
						const std::array<double, 2> place = after.To(of.WayAt(at.X, at.Z));
						if (std::hypot(place[0], place[1]) < 2'000.0) with(place, at.Y, section);
					}
			};
			struct Laid {
				std::array<double, 2> Place;
				float Height, Way, Silt;
			};
			std::vector<Laid> first;
			sections(window, [&](const auto &place, float height, const ChannelSection &section) {
				first.push_back({place, height, section.Way, section.Silt});
			});
			sections(after, [&](const auto &place, float height, const ChannelSection &section) {
				for (const Laid &other : first) {
					if (std::hypot(other.Place[0] - place[0], other.Place[1] - place[1]) > 0.1) continue;
					if (std::abs(other.Height - height) > 0.01f) continue;
					++same;
					const float way = std::abs(std::remainder(other.Way - section.Way, 1'024.0f));
					apart = std::max({apart, way, 10.0f * std::abs(other.Silt - section.Silt)});
				}
			});
		}

		// For a picture of a wide piece of the ground there are the same ones, without sections.
		const RiverWindow wide = LayRivers(ball, up, 60'000.0, RiverDetail::Lines);
		CHECK(wide.Channels == nullptr);
		CHECK(wide.Reach == 60'000.0);
		const auto drawn = [&](const std::array<double, 2> &at) {
			return std::ranges::any_of(wide.Points, [&](const ChannelPoint &point) {
				return std::hypot(double(point.Position.X) - at[0], double(point.Position.Z) - at[1]) < 0.5;
			});
		};
		size_t ends = 0;
		for (const RiverStretch &stretch : wide.Stretches) {
			CHECK(stretch.First == ends);
			ends += stretch.Count;
		}
		CHECK(ends == wide.Points.size());

		// And every one that runs in the open near by is among them.
		for (uint32_t node = 0; node < rivers.Nodes().size(); ++node) {
			if (rivers.Nodes()[node].Next == PlanetRivers::NOWHERE) continue;
			if (Dot(rivers.Nodes()[node].Way, up) < std::cos(1.1 * window.Reach / ball.Radius)) continue;
			for (const PlanetRivers::Point &point : rivers.PointsFrom(node)) {
				const std::array<double, 2> at = window.To(point.Way);
				if (std::hypot(at[0], at[1]) > window.Reach || point.Level < 0.05) continue;
				const float still = ball.Land->LakeAt(point.Way).Share;
				unpainted += still < 0.9f && !drawn(at) ? 1 : 0;
				if (still > 0.0f) continue;
				++seen;
				const auto spot = channels.At(float(at[0]), float(at[1]));
				lost += !spot || std::abs(double(spot->SurfaceY) - point.Level) > 0.1 ? 1 : 0;
				if (spot)
					brownest = std::max(brownest, spot->Silt), clearest = std::min(clearest, spot->Silt);
			}
		}
	}
	INFO(
		sections << " sections, " << meetings << " meetings, " << seen << " points, " << off
				 << " m off the middle at most"
	);
	INFO(
		same << " sections in two windows, " << apart << " m apart along the river, the pattern " << pattern
	);
	CHECK(sections > 10'000);
	CHECK(same > 300);
	CHECK(apart < 0.3f);
	CHECK(pattern < 0.02);
	CHECK(meetings > 5);
	CHECK(seen > 500);
	CHECK(beside == 0);
	// Where two meet their levels run into each other, and only in the ground.
	CHECK(high * 10'000 < sections);
	CHECK(wrong == 0);
	CHECK(lost == 0);
	// Who is in the water is told how brown it is.
	CHECK(brownest > clearest + 0.3f);
	CHECK(brownest <= 1.0f);
	CHECK(unpainted == 0);
}

TEST_CASE(
	"A river is brown where it is wide, slow and warm, and clear in the mountains", "[water][planets][rivers]"
) {
	const float brook = RiverSiltOf(3.0f, 0.08f, 2.0f, 0.5f), torrent = RiverSiltOf(30.0f, 0.03f, 6.0f, 0.6f);
	const float lowland = RiverSiltOf(40.0f, 0.002f, 14.0f, 0.5f),
				forest = RiverSiltOf(80.0f, 0.0005f, 25.0f, 0.95f);
	CHECK(brook < 0.05f);
	CHECK(torrent > brook);
	CHECK(lowland > torrent + 0.2f);
	CHECK(forest > 0.95f);
	// A small slow river of the rain forest has more in it than one of the steppe.
	CHECK(RiverSiltOf(8.0f, 0.001f, 25.0f, 0.95f) > RiverSiltOf(8.0f, 0.001f, 25.0f, 0.2f) + 0.1f);
}
