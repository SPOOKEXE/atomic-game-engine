// What sparse handle ranges cost a store, against a store that has none.
//
// Both stores hold the same number of the same rows. In the split one, half were
// authored before the split and half were minted from a block of their own. The
// rows with no split are also the ones to compare before and after a change to
// `SparseSet`.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Bench.hpp>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.ecs.bench.handleranges")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::ecs::ApplyMode;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::testing::Consume;

namespace handle_range_bench {
	struct Position {
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
	};
}

namespace {
	using handle_range_bench::Position;

	constexpr size_t ENTITIES = 100'000;
	constexpr size_t STRIDE = 7'919;

	struct World {
		std::unique_ptr<Store> Contents;
		// Visited in strides, so a lookup does not ride the page the last one read.
		std::vector<Entity> Order;
		std::vector<std::byte> Saved;
	};

	// Built on the thread that runs the bodies, because a store binds to it.
	World &WorldOf(bool split) {
		static World worlds[2];
		World &world = worlds[split ? 1 : 0];
		if (world.Contents != nullptr) return world;
		Components::Register<Position>("bench.ranges.Position");
		world.Contents = std::make_unique<Store>(split ? "ranges-split" : "ranges-one");
		std::vector<Entity> made;
		for (size_t index = 0; index < ENTITIES; index++) {
			if (split && index == ENTITIES / 2 && !world.Contents->SplitHandles(7))
				throw std::runtime_error("fixture split");
			const Entity entity = world.Contents->Create();
			world.Contents->Set(entity, Position{static_cast<float>(index), 0.0f, 0.0f});
			made.push_back(entity);
		}
		for (size_t index = 0; index < ENTITIES; index++)
			world.Order.push_back(made[index * STRIDE % ENTITIES]);
		ByteWriter writer;
		if (!world.Contents->Save(writer)) throw std::runtime_error("fixture snapshot");
		world.Saved.assign(writer.Bytes().begin(), writer.Bytes().end());
		return world;
	}

	void Lookups(bool split) {
		const World &world = WorldOf(split);
		float sum = 0.0f;
		for (int pass = 0; pass < 10; pass++) {
			for (const Entity entity : world.Order)
				sum += world.Contents->Get<Position>(entity)->X;
		}
		Consume(sum);
	}

	void Spawns(bool split) {
		Store &store = *WorldOf(split).Contents;
		for (size_t index = 0; index < ENTITIES; index++) {
			const Entity entity = store.Create();
			store.Destroy(entity);
		}
	}

	void Saves(bool split) {
		const World &world = WorldOf(split);
		ByteWriter writer;
		Consume(world.Contents->Save(writer));
		Consume(writer.Size());
	}

	// What a joining client does with the world it is sent.
	void Joins(bool split) {
		const World &world = WorldOf(split);
		Store replica("ranges-replica");
		ByteReader reader(world.Saved);
		Consume(replica.Apply(reader, ApplyMode::Authoritative));
	}
}

BENCH("one range - 1M lookups", 1) {
	Lookups(false);
}
BENCH("one range - 100k spawn and destroy", 1) {
	Spawns(false);
}
BENCH("one range - save 100k", 1) {
	Saves(false);
}
BENCH("one range - join 100k", 1) {
	Joins(false);
}
BENCH("split range - 1M lookups", 1) {
	Lookups(true);
}
BENCH("split range - 100k spawn and destroy", 1) {
	Spawns(true);
}
BENCH("split range - save 100k", 1) {
	Saves(true);
}
BENCH("split range - join 100k", 1) {
	Joins(true);
}
