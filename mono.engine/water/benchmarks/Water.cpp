// What a tick of water costs: the push on many floating boxes, a long river
// asked about a place, and a step of a simulated body.

#include "../tests/WaterWorld.hpp"

#include <engine/testing/Bench.hpp>
#include <engine/water/ShallowWater.hpp>
#include <engine/water/WaterField.hpp>

#include <cmath>
#include <map>
#include <memory>
#include <utility>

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

	// 128 points, 20 metres apart, winding and falling.
	const water::WaterField &LongRiver() {
		static WaterWorld world;
		static const water::WaterField field = [] {
			const ecs::Entity river = world.Store.CreateInstance(scene::WaterBodyClass(), "River");
			world.Store.SetParent(river, world.Workspace);
			world.Store.GetMutable<scene::WaterBody>(river)->Shape = scene::WaterShape::River;
			for (int point = 0; point < scene::MAX_WATER_POINTS; point++) {
				const ecs::Entity entity = world.Store.CreateInstance(scene::WaterPointClass(), "Point");
				world.Store.SetParent(entity, river);
				const float along = static_cast<float>(point);
				world.Store.Set(
					entity,
					scene::Transform{core::CFrame{
						core::Vector3{along * 20.0f, along * -0.1f, 30.0f * std::sin(along * 0.4f)}
					}}
				);
			}
			return water::CompileWater(world.Store, 1.0);
		}();
		return field;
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

BENCH("simulated body: one tick of 128 by 128 cells of half a metre", 60) {
	StepCells(60);
}
