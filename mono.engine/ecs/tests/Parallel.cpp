#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.ecs.parallel")
TEST_DEPENDS("engine.ecs.store")
TEST_DEPENDS("engine.parallel.jobs")

// EachBatchParallel hands every slice the index its rows occupy in the whole
// iteration, which is the only thing that makes a packed output array safe to
// fill from several threads at once. These cases are about that index.

using Catch::Approx;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::parallel::Jobs;

namespace parallel_test {
	struct Position {
		float X = 0.0f;
	};

	struct Velocity {
		float X = 1.0f;
	};

	struct Marker {
		int Value = 0;
	};

	struct Pool {
		explicit Pool(unsigned workers) {
			engine::parallel::Jobs::Start(workers);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	};

	// Holds the dispatching thread inside its ranges until another thread has
	// run one too, so "more than one thread took part" is a fact rather than a
	// race the workers usually win. The deadline only bounds a broken pool.
	struct Rendezvous {
		std::thread::id Caller = std::this_thread::get_id();
		std::atomic<bool> OtherArrived{false};

		void Arrive() {
			if (std::this_thread::get_id() != Caller) {
				OtherArrived.store(true);
				return;
			}
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
			while (!OtherArrived.load() && std::chrono::steady_clock::now() < deadline) {
				std::this_thread::yield();
			}
		}
	};

	void Fill(Store &store, size_t count) {
		for (size_t index = 0; index < count; index++) {
			const Entity entity = store.Create();
			store.Set<Position>(entity, Position{0.0f});
			store.Set<Velocity>(entity, Velocity{static_cast<float>(index)});
		}
	}
}

using namespace parallel_test;

TEST_CASE("every entity of every archetype is visited once with its own components", "[parallel]") {
	Pool pool{4};
	Store store("test");

	// Two archetypes: with and without Marker. Tables are walked in order and
	// each is partitioned, so both have to be covered. The entity comes from
	// the iterator's array while the components come from the column, and they
	// are indexed separately: an off-by-one between them would pair every
	// entity with its neighbour's data.
	constexpr size_t COUNT = 10'000;
	std::vector<Entity> created;
	for (size_t index = 0; index < COUNT; index++) {
		const Entity entity = store.Create();
		store.Set<Velocity>(entity, Velocity{static_cast<float>(index)});
		if (index % 3 == 0) {
			store.Set<Marker>(entity, Marker{1});
		}
		created.push_back(entity);
	}

	std::vector<std::atomic<int>> visits(COUNT);
	std::atomic<size_t> total{0};
	std::atomic<size_t> mismatched{0};
	store.EachParallel<const Velocity>(
		[&](Entity entity, const Velocity &velocity) {
			const auto index = static_cast<size_t>(velocity.X);
			visits[index].fetch_add(1, std::memory_order_relaxed);
			total.fetch_add(1, std::memory_order_relaxed);
			if (created[index] != entity) {
				mismatched.fetch_add(1, std::memory_order_relaxed);
			}
		},
		64
	);

	REQUIRE(total.load() == COUNT);
	REQUIRE(mismatched.load() == 0);
	for (size_t index = 0; index < COUNT; index++) {
		REQUIRE(visits[index].load() == 1);
	}

	bool called = false;
	store.EachParallel<const Position>([&](Entity, const Position &) { called = true; });
	REQUIRE_FALSE(called);
}

TEST_CASE("parallel writes land and equal the serial result", "[parallel]") {
	Pool pool{4};

	// The property that matters. A parallel pass that is faster and different
	// is not an optimisation.
	Store serial("serial");
	Store parallel("parallel");
	Fill(serial, 4'096);
	Fill(parallel, 4'096);

	const auto step = [](Position &position, const Velocity &velocity) {
		position.X += velocity.X * 0.5f + 1.0f;
	};

	for (int tick = 0; tick < 8; tick++) {
		serial.Each<Position, const Velocity>([&](Entity, Position &position, const Velocity &velocity) {
			step(position, velocity);
		});
		parallel.EachParallel<Position, const Velocity>(
			[&](Entity, Position &position, const Velocity &velocity) { step(position, velocity); }
		);
	}

	std::vector<float> serialResults;
	std::vector<float> parallelResults;
	serial.Each<const Position>([&](Entity, const Position &p) { serialResults.push_back(p.X); });
	parallel.Each<const Position>([&](Entity, const Position &p) { parallelResults.push_back(p.X); });

	REQUIRE(serialResults.size() == parallelResults.size());
	for (size_t index = 0; index < serialResults.size(); index++) {
		REQUIRE(serialResults[index] == Approx(parallelResults[index]));
	}
}

TEST_CASE("work actually reaches more than one thread", "[parallel]") {
	Pool pool{4};
	Store store("test");
	Fill(store, 50'000);

	// The calling thread drains ranges too, so without the rendezvous one
	// dispatch finishing before a worker wakes would be allowed.
	Rendezvous rendezvous;
	std::mutex guard;
	std::set<std::thread::id> threads;
	store.EachParallel<const Position>(
		[&](Entity, const Position &) {
			{
				std::lock_guard lock(guard);
				threads.insert(std::this_thread::get_id());
			}
			rendezvous.Arrive();
		},
		512
	);

	REQUIRE(threads.size() > 1);
}

TEST_CASE("a table above the dispatch floor still wakes the pool", "[parallel]") {
	// **The chunk split must never reach the dispatch decision.** `Jobs::For`
	// refuses to hand over anything below `MINIMUM_GRAINS` grains - 32 768
	// indices at the default - and it is handed `slice.Rows`. So a `VisitTables`
	// that yielded one slice per chunk instead of one per table would put every
	// dispatch under that floor, and a 500k parallel iteration would quietly run
	// serially: a measured 3.5x, lost with every other case in this file still
	// green. The chunk division belongs inside the worker body, and this is the
	// case that says so. Inline, the rendezvous never meets another thread and
	// the batch reports one participant.
	Pool pool{4};
	Store store("test");
	Fill(store, Jobs::DEFAULT_GRAIN * Jobs::MINIMUM_GRAINS + Jobs::DEFAULT_GRAIN);

	Rendezvous rendezvous;
	store.EachBatchParallel<Position, const Velocity>(
		[&](size_t, size_t rows, Position *positions, const Velocity *velocities) {
			for (size_t row = 0; row < rows; row++) {
				positions[row].X += velocities[row].X;
			}
			rendezvous.Arrive();
		}
	);

	REQUIRE(Jobs::LastBatch().Participants > 1);
}

TEST_CASE("ten thousand rows at the default grain never reach the pool", "[parallel]") {
	// **The size `engine.ecs.bench.iteration` measures `EachParallel` at, pinned
	// here so that suite's numbers cannot be misread.** 10k rows is under
	// `DEFAULT_GRAIN * MINIMUM_GRAINS`, so that benchmark times the inline path
	// and any movement in it is the optimiser or the storage - never the job
	// system. D00012 nearly concluded the opposite from it.
	//
	// Not a retry loop, unlike the cases above: those allow one participant and
	// look for more, and this one requires exactly one every single time.
	Pool pool{4};
	Store store("test");
	Fill(store, 10'000);

	REQUIRE(10'000 < Jobs::DEFAULT_GRAIN * Jobs::MINIMUM_GRAINS);

	for (int attempt = 0; attempt < 25; attempt++) {
		store.EachParallel<Position, const Velocity>(
			[](Entity, Position &position, const Velocity &velocity) { position.X += velocity.X; }
		);
		REQUIRE(Jobs::LastBatch().Participants == 1);
	}
}

TEST_CASE("a small set runs inline rather than paying for a handover", "[parallel]") {
	Pool pool{4};
	Store store("test");
	Fill(store, 8);

	std::mutex guard;
	std::set<std::thread::id> threads;

	store.EachParallel<const Position>(
		[&](Entity, const Position &) {
			std::lock_guard lock(guard);
			threads.insert(std::this_thread::get_id());
		},
		256
	);

	REQUIRE(threads.size() == 1);
	REQUIRE(*threads.begin() == std::this_thread::get_id());
}

TEST_CASE("every parallel form works with no job pool at all", "[parallel]") {
	engine::parallel::Jobs::Stop();

	// A unit test, the asset cooker and a headless tool all run without a
	// pool, and Jobs::For runs inline when there is nobody to hand work to.
	Store store("test");
	constexpr size_t COUNT = 1'000;
	Fill(store, COUNT);

	std::atomic<size_t> visited{0};
	store.EachParallel<const Position>([&](Entity, const Position &) { visited.fetch_add(1); });
	REQUIRE(visited.load() == COUNT);

	std::vector<float> output(COUNT, -1.0f);
	const size_t batched = store.EachBatchParallel<const Velocity>(
		[&output](size_t first, size_t rows, const Velocity *velocities) {
			for (size_t row = 0; row < rows; row++) {
				output[first + row] = velocities[row].X;
			}
		}
	);
	REQUIRE(batched == COUNT);
	for (size_t index = 0; index < COUNT; index++) {
		REQUIRE(output[index] == static_cast<float>(index));
	}
}

// ---------------------------------------------------------------------------
// EachBatchParallel
// ---------------------------------------------------------------------------

TEST_CASE("batched parallel slices cover a packed output exactly once across archetypes", "[parallel]") {
	Pool pool{4};
	Store store("test");

	size_t calls = 0;
	REQUIRE(store.EachBatchParallel<const Marker>([&calls](size_t, size_t, const Marker *) { calls++; }) == 0);
	REQUIRE(calls == 0);

	// Two tables, so `first` has to carry across the boundary rather than
	// restarting - the bug that silently overwrites the first table's output
	// with the second table's. Two slices overlapping is a race that shows up
	// as a torn draw list once in a thousand frames; counting writes per slot
	// catches it deterministically.
	constexpr size_t WITH_MARKER = 3'000;
	constexpr size_t WITHOUT = 7'000;
	for (size_t index = 0; index < WITH_MARKER + WITHOUT; index++) {
		const Entity entity = store.Create();
		store.Set<Velocity>(entity, Velocity{static_cast<float>(index)});
		if (index < WITH_MARKER) {
			store.Set<Marker>(entity, Marker{1});
		}
	}

	// The whole contract, exercised the way a caller uses it: every slice
	// writes into its own range of one packed array, with no atomic and no
	// locking, and every slot is filled exactly once.
	std::vector<std::atomic<int>> writes(WITH_MARKER + WITHOUT);
	for (auto &slot : writes) {
		slot.store(0, std::memory_order_relaxed);
	}
	std::vector<float> output(WITH_MARKER + WITHOUT, -1.0f);
	const size_t visited = store.EachBatchParallel<const Velocity>(
		[&](size_t first, size_t rows, const Velocity *velocities) {
			for (size_t row = 0; row < rows; row++) {
				writes[first + row].fetch_add(1, std::memory_order_relaxed);
				output[first + row] = velocities[row].X;
			}
		}
	);

	REQUIRE(visited == WITH_MARKER + WITHOUT);
	for (size_t index = 0; index < writes.size(); index++) {
		REQUIRE(writes[index].load(std::memory_order_relaxed) == 1);
		REQUIRE(output[index] >= 0.0f);
	}
}

TEST_CASE("the batched parallel order is the batched serial order", "[parallel]") {
	Pool pool{4};
	Store store("test");
	constexpr size_t COUNT = 5'000;
	Fill(store, COUNT);

	// Determinism is the reason `first` exists rather than an atomic cursor. A
	// draw list that reshuffles between frames is one that cannot be compared
	// between frames, and a recorded run stops replaying.
	std::vector<float> serial;
	serial.reserve(COUNT);
	store.EachBatch<const Velocity>([&serial](size_t rows, const Velocity *velocities) {
		for (size_t row = 0; row < rows; row++) {
			serial.push_back(velocities[row].X);
		}
	});

	std::vector<float> parallel(COUNT, -1.0f);
	store.EachBatchParallel<const Velocity>(
		[&parallel](size_t first, size_t rows, const Velocity *velocities) {
			for (size_t row = 0; row < rows; row++) {
				parallel[first + row] = velocities[row].X;
			}
		}
	);

	REQUIRE(serial == parallel);
}

TEST_CASE("batched parallel entities share the component row order", "[parallel]") {
	Pool pool{4};
	Store store("test");
	constexpr size_t COUNT = 5'000;
	std::vector<Entity> created;
	created.reserve(COUNT);
	for (size_t index = 0; index < COUNT; index++) {
		const Entity entity = store.Create();
		store.Set<Velocity>(entity, Velocity{static_cast<float>(index)});
		created.push_back(entity);
	}

	std::vector<Entity> entities(COUNT);
	std::vector<float> values(COUNT, -1.0f);
	const size_t visited = store.EachBatchEntitiesParallel<const Velocity>(
		[&](size_t first, size_t rows, const Entity *batch, const Velocity *velocities) {
			for (size_t row = 0; row < rows; row++) {
				entities[first + row] = batch[row];
				values[first + row] = velocities[row].X;
			}
		}
	);

	REQUIRE(visited == COUNT);
	REQUIRE(entities == created);
	for (size_t index = 0; index < COUNT; index++) {
		REQUIRE(values[index] == static_cast<float>(index));
	}
}

