// What a tick of water costs: the push on many floating boxes, a long river
// asked about a place, and a step of a simulated body.

#include "../tests/WaterWorld.hpp"

#include <engine/core/Random.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/water/ShallowWater.hpp>
#include <engine/water/ShoreMap.hpp>
#include <engine/water/Shores.hpp>
#include <engine/water/WaterField.hpp>

#include <cmath>
#include <map>
#include <memory>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.water.bench.water")

namespace {
	using namespace engine;
	using water::testing::TICK;
	using water::testing::WaterWorld;

	scene::WaterWaves SwellOf(int waves) {
		scene::WaterWaves settings;
		settings.Count = waves;
		return settings;
	}

	// Boxes afloat on a swell, which never fall asleep.
	WaterWorld &Afloat(int boxes, int waves) {
		static std::map<std::pair<int, int>, std::unique_ptr<WaterWorld>> worlds;
		auto &world = worlds[{boxes, waves}];
		if (world != nullptr) return *world;
		world = std::make_unique<WaterWorld>();
		world->Lake({400.0f, 20.0f, 400.0f}, SwellOf(waves));
		const int across = static_cast<int>(std::ceil(std::sqrt(static_cast<float>(boxes))));
		for (int box = 0; box < boxes; box++) {
			const float x = static_cast<float>(box % across - across / 2) * 3.0f;
			const float z = static_cast<float>(box / across - across / 2) * 3.0f;
			world->Box({x, 0.0f, z}, {0.5f, 0.5f, 0.5f}, 500.0f);
		}
		world->Run(1.0f);
		return *world;
	}

	// A thousand boxes round a block of rock in an ocean that has a shore, once its map is
	// all there is.
	WaterWorld &AfloatOnShore() {
		static const std::unique_ptr<WaterWorld> held = [] {
			auto world = std::make_unique<WaterWorld>();
			const ecs::Entity ocean = world->Lake({400.0f, 20.0f, 400.0f}, SwellOf(12));
			auto *settings = world->Store.GetMutable<scene::WaterBody>(ocean);
			settings->Shape = scene::WaterShape::Ocean;
			settings->ShoreWaves = true;
			water::testing::Block(*world, {0.0f, -9.5f, 0.0f}, {60.0f, 22.0f, 60.0f});
			for (int box = 0; box < 1000; box++) {
				const float angle = static_cast<float>(box) * 0.05f;
				const float away = 48.0f + static_cast<float>(box / 126) * 3.0f;
				world->Box(
					{std::cos(angle) * away, 0.0f, std::sin(angle) * away}, {0.5f, 0.5f, 0.5f}, 500.0f
				);
			}
			while (water::ShoreOf(world->Store, ocean).Map == nullptr ||
				   water::ShoreOf(world->Store, ocean).Share < 1.0f)
				world->Run(0.25f);
			return world;
		}();
		return *held;
	}

	void StepBoxes(int boxes, int waves, size_t iterations) {
		WaterWorld &world = Afloat(boxes, waves);
		for (size_t iteration = 0; iteration < iterations; iteration++)
			water::StepWater(world.Store);
	}

	// How high the water stands over places on a swell.
	void AskHeights(int waves, int places) {
		static std::map<int, water::WaterField> fields;
		auto found = fields.find(waves);
		if (found == fields.end()) {
			WaterWorld world;
			world.Lake({400.0f, 20.0f, 400.0f}, SwellOf(waves));
			found = fields.emplace(waves, water::CompileWater(world.Store, 1.0)).first;
		}
		for (int place = 0; place < places; place++)
			testing::Consume(found->second.At(
				{static_cast<float>(place % 97) - 48.0f, 0.0f, static_cast<float>(place % 89) - 44.0f}
			));
	}

	// Where the long river runs at a share of its points: 20 metres from one to the
	// next, winding and falling.
	core::Vector3 OnLongRiver(float point) {
		return {point * 20.0f, point * -0.1f, 30.0f * std::sin(point * 0.4f)};
	}

	std::unique_ptr<WaterWorld> MakeLongRiver() {
		auto world = std::make_unique<WaterWorld>();
		const ecs::Entity river = world->Store.CreateInstance(scene::WaterBodyClass(), "River");
		world->Store.SetParent(river, world->Workspace);
		world->Store.GetMutable<scene::WaterBody>(river)->Shape = scene::WaterShape::River;
		for (int point = 0; point < scene::MAX_WATER_POINTS; point++) {
			const ecs::Entity entity = world->Store.CreateInstance(scene::WaterPointClass(), "Point");
			world->Store.SetParent(entity, river);
			const core::CFrame frame{OnLongRiver(static_cast<float>(point))};
			world->Store.Set(entity, scene::Transform{frame});
		}
		return world;
	}

	WaterWorld &LongRiverWorld() {
		static const std::unique_ptr<WaterWorld> held = MakeLongRiver();
		return *held;
	}

	// A thousand boxes down the length of that river.
	WaterWorld &AfloatOnLongRiver() {
		static const std::unique_ptr<WaterWorld> held = [] {
			auto world = MakeLongRiver();
			for (int box = 0; box < 1000; box++)
				world->Box(OnLongRiver(1.0f + static_cast<float>(box) * 0.125f), {0.5f, 0.5f, 0.5f}, 500.0f);
			world->Run(1.0f);
			return world;
		}();
		return *held;
	}

	const water::WaterField &LongRiver() {
		static const water::WaterField field = water::CompileWater(LongRiverWorld().Store, 1.0);
		return field;
	}

	// 860 winding rivers over 60 kilometres by 60, 2,400 kilometres of them with a point
	// every 50 metres.
	struct Network {
		std::vector<water::ChannelPoint> Points;
		std::vector<water::RiverStretch> Stretches;
	};
	const Network &Rivers() {
		static const Network network = [] {
			Network made;
			uint32_t drawn = 0;
			const auto between = [&](float low, float high) {
				return core::Random::Range(drawn++, 11, low, high);
			};
			for (int river = 0; river < 860; river++) {
				made.Stretches.push_back({static_cast<uint32_t>(made.Points.size()), 57});
				core::Vector3 at{between(-3.0e4f, 3.0e4f), 400.0f, between(-3.0e4f, 3.0e4f)};
				float heading = between(0.0f, 6.28f);
				for (int point = 0; point < 57; point++) {
					made.Points.push_back({at, {between(2.0f, 30.0f), between(0.3f, 3.0f), 1.5f}});
					heading += between(-0.4f, 0.4f);
					at = at + core::Vector3{std::cos(heading) * 50.0f, -1.0f, std::sin(heading) * 50.0f};
				}
			}
			return made;
		}();
		return network;
	}

	// Places on the water of that network, a thousand, within two kilometres.
	const std::vector<core::Vector3> &AfloatOnRivers(const water::RiverChannels &rivers) {
		static const std::vector<core::Vector3> places = [&] {
			std::vector<core::Vector3> found;
			for (uint32_t draw = 0; found.size() < 1000; draw++) {
				const core::Vector3 place{
					core::Random::Range(draw, 1, -2000.0f, 2000.0f),
					0.0f,
					core::Random::Range(draw, 2, -2000.0f, 2000.0f)
				};
				if (rivers.At(place.X, place.Z)) found.push_back(place);
			}
			return found;
		}();
		return places;
	}

	// A round island with a gentle beach, on the widest grid a shore map has.
	const water::ShoreGround &RoundIsland() {
		static const water::ShoreGround ground = [] {
			constexpr int32_t SIDE = water::MAX_SHORE_CELLS;
			water::ShoreGround made{SIDE, SIDE, 0.65f, 14.0f, {}};
			for (int32_t cell = 0; cell < SIDE * SIDE; cell++) {
				const float x = static_cast<float>(cell % SIDE - SIDE / 2) * made.CellMetres;
				const float z = static_cast<float>(cell / SIDE - SIDE / 2) * made.CellMetres;
				const float over = std::max((60.0f - std::sqrt(x * x + z * z)) / 10.0f, -made.Floor);
				made.Steps.push_back(static_cast<uint16_t>((over + made.Floor) / scene::WATER_TILE_STEP));
			}
			return made;
		}();
		return ground;
	}

	// A dam break over a rough bed, started again when it has settled.
	void StepCells(size_t iterations) {
		water::ShallowGrid grid;
		grid.Resize(128, 128, 0.5f);
		for (int32_t z = 0; z < 128; z++)
			for (int32_t x = 0; x < 128; x++) {
				const size_t cell = grid.Index(x, z);
				grid.Bed[cell] =
					0.1f * std::sin(static_cast<float>(x) * 0.3f) * std::cos(static_cast<float>(z) * 0.2f);
				grid.Water[cell] = x < 40 ? 2.0f : 0.0f;
			}
		water::ShallowInput input;
		input.Seconds = TICK;
		input.Gravity = 9.81f;
		for (size_t iteration = 0; iteration < iterations; iteration++)
			testing::Consume(water::StepShallow(grid, input));
	}
}

BENCH("water step: 100 floating boxes, 12 waves", 100) {
	StepBoxes(100, 12, 100);
}

BENCH("water step: 1,000 floating boxes, 8 waves", 20) {
	StepBoxes(1000, 8, 20);
}

BENCH("water step: 1,000 floating boxes, 12 waves", 20) {
	StepBoxes(1000, 12, 20);
}

BENCH("water step: 4,000 floating boxes, 12 waves", 5) {
	StepBoxes(4000, 12, 5);
}

BENCH("water step: 1,000 floating boxes on a shore, 12 waves", 20) {
	WaterWorld &world = AfloatOnShore();
	for (int iteration = 0; iteration < 20; iteration++)
		water::StepWater(world.Store);
}

BENCH("water step: 1,000 floating boxes on a river of 128 points", 20) {
	WaterWorld &world = AfloatOnLongRiver();
	for (int iteration = 0; iteration < 20; iteration++)
		water::StepWater(world.Store);
}

BENCH("height of a swell of 8 waves over a place", 10000) {
	AskHeights(8, 10000);
}

BENCH("height of a swell of 12 waves over a place", 10000) {
	AskHeights(12, 10000);
}

BENCH("water step: a world without water", 10000) {
	static WaterWorld dry;
	for (int iteration = 0; iteration < 10000; iteration++)
		water::StepWater(dry.Store);
}

BENCH("river of 128 points: one question", 1000) {
	const water::WaterField &field = LongRiver();
	for (int iteration = 0; iteration < 1000; iteration++)
		testing::Consume(field.At({static_cast<float>(iteration) * 2.5f, 0.0f, 0.0f}));
}

BENCH("river of 128 points: compiled again unchanged", 1000) {
	WaterWorld &world = LongRiverWorld();
	(void)LongRiver();
	for (int iteration = 0; iteration < 1000; iteration++)
		testing::Consume(water::CompileWater(world.Store, 1.0));
}

BENCH("860 rivers, 2,400 km: cut into pieces", 1) {
	const Network &network = Rivers();
	const water::RiverChannels made(network.Points, network.Stretches, 0.0f);
	testing::Consume(made.Pieces().size());
}

BENCH("860 rivers, 2,400 km: 1,000 places on the water, 8 questions each", 1) {
	static const water::RiverChannels rivers(Rivers().Points, Rivers().Stretches, 0.0f);
	const std::vector<core::Vector3> &places = AfloatOnRivers(rivers);
	for (const core::Vector3 &place : places)
		for (int corner = 0; corner < 8; corner++)
			testing::Consume(rivers.At(
				place.X + static_cast<float>(corner & 1), place.Z + static_cast<float>(corner >> 1) * 0.5f
			));
}

BENCH("860 rivers, 2,400 km: the pieces 4 km round an eye", 100) {
	static const water::RiverChannels rivers(Rivers().Points, Rivers().Stretches, 0.0f);
	std::vector<uint32_t> found;
	for (int eye = 0; eye < 100; eye++) {
		const float x = static_cast<float>(eye) * 100.0f;
		rivers.Over({{x - 4096.0f, 0.0f, -4096.0f}, {x + 4096.0f, 0.0f, 4096.0f}}, found);
		testing::Consume(found.size());
	}
}

BENCH("simulated body: one tick of 128 by 128 cells of half a metre", 60) {
	StepCells(60);
}

BENCH("shore map: 512 by 512 cells for one heading, whole", 1) {
	water::ShoreBake bake(RoundIsland(), {});
	testing::Consume(bake.Step(static_cast<size_t>(-1)));
}
