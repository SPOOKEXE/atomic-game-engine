// One world copied off a host, across the link, and back into a universe.

#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Checkpoint.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <utility>
#include <vector>

TEST_SUITE_ID("engine.world.checkpoint")
TEST_TIER("fast")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::ecs::Store;
using engine::world::BusKind;
using engine::world::BusStatus;
using engine::world::Checkpoint;
using engine::world::CheckpointAssembly;
using engine::world::CheckpointPiece;
using engine::world::CutCheckpoint;
using engine::world::Postbox;
using engine::world::Universe;
using engine::world::WorldSettings;
using engine::world::WorldStatus;

namespace {
	struct Crown {
		int Value = 0;
	};

	Checkpoint Numbered(size_t bytes) {
		Checkpoint checkpoint{Name("arena"), 90, std::vector<std::byte>(bytes)};
		for (size_t index = 0; index < bytes; index++) {
			checkpoint.State[index] = static_cast<std::byte>(index * 31 + (index >> 8));
		}
		return checkpoint;
	}

	WorldSettings Named(const char *name) {
		WorldSettings settings;
		settings.Name = Name(name);
		settings.TickRate = 60.0;
		return settings;
	}
}

TEST_CASE("a checkpoint survives being cut up and put back together", "[world][checkpoint]") {
	const Checkpoint whole = Numbered(engine::world::CHECKPOINT_PIECE_BYTES * 2 + 17);
	CheckpointAssembly assembly;
	size_t pieces = 0;
	bool complete = false;
	for (uint64_t offset = 0; offset < whole.State.size();) {
		REQUIRE_FALSE(complete);
		CheckpointPiece piece = CutCheckpoint(whole, offset);
		offset += piece.Bytes.size();
		pieces++;
		complete = assembly.Add(std::move(piece));
	}
	CHECK(pieces == 3);
	REQUIRE(complete);

	const Checkpoint back = assembly.Take();
	CHECK(back.World == whole.World);
	CHECK(back.Tick == whole.Tick);
	CHECK(back.State == whole.State);
	CHECK_FALSE(assembly.Take().World.IsValid());
}

TEST_CASE("pieces that do not follow on are dropped, and a fresh start recovers", "[world][checkpoint]") {
	const Checkpoint whole = Numbered(engine::world::CHECKPOINT_PIECE_BYTES + 5);
	const CheckpointPiece first = CutCheckpoint(whole, 0);
	const CheckpointPiece second = CutCheckpoint(whole, first.Bytes.size());

	// A second half with no first, one from another tick, one for another world
	// and one sent twice. None may complete anything.
	const auto refuses = [&](CheckpointPiece odd, bool started) {
		CheckpointAssembly assembly;
		if (started) REQUIRE_FALSE(assembly.Add(first));
		CHECK_FALSE(assembly.Add(std::move(odd)));
		CHECK_FALSE(assembly.Add(second));
		CHECK_FALSE(assembly.Take().World.IsValid());
		REQUIRE_FALSE(assembly.Add(first));
		CHECK(assembly.Add(second));
	};
	refuses(second, false);
	CheckpointPiece other = second;
	other.Tick++;
	refuses(other, true);
	other = second;
	other.World = Name("lobby");
	refuses(other, true);
	other = second;
	other.Bytes.push_back(std::byte{1});
	refuses(other, true);

	// A size no world may have is refused before anything is kept.
	CheckpointPiece huge = first;
	huge.Total = engine::world::MAXIMUM_CHECKPOINT_BYTES + 1;
	CheckpointAssembly assembly;
	CHECK_FALSE(assembly.Add(huge));
	CHECK_FALSE(assembly.Take().World.IsValid());
}

TEST_CASE("one world leaves a universe and comes back in another", "[world][checkpoint]") {
	Universe source;
	const auto arena = source.Create(Named("arena"));
	source.Enter(arena, [](Store &store) { store.Set(store.Create(), Crown{7}); });
	for (int tick = 0; tick < 5; tick++) {
		source.Tick(1.0f / 60.0f);
	}
	ByteWriter writer;
	REQUIRE(source.SaveWorld(arena, writer));

	// The same world with a write on its way to the buses, which the driver has
	// applied by the time anybody restores the copy. It is not applied twice.
	{
		source.Enter(arena, [](Store &store) {
			REQUIRE(Postbox(store).Set(BusKind::DataStore, "gold", std::vector<std::byte>(4)).Expected());
		});
		ByteWriter posted;
		REQUIRE(source.SaveWorld(arena, posted));
		Universe elsewhere;
		ByteReader reader(posted.Bytes());
		const auto again = elsewhere.LoadWorld(reader, Name("arena"));
		elsewhere.Tick(1.0f / 60.0f);
		CHECK(elsewhere.Peek(BusKind::DataStore, Name("gold"), nullptr) == BusStatus::NotFound);
		elsewhere.Enter(again, [](Store &store) { CHECK(Postbox(store).Deliveries().empty()); });
	}

	Universe target;
	const auto lobby = target.Create(Named("lobby"));
	ByteReader reader(writer.Bytes());
	const auto back = target.LoadWorld(reader, Name("arena"));
	REQUIRE(back.IsValid());
	CHECK(back != lobby);
	CHECK(target.SettingsOf(back).TickRate == 60.0);
	CHECK_FALSE(target.IsRemote(back));
	int total = 0;
	target.Enter(back, [&total](Store &store) {
		store.Each<Crown>([&total](auto, const Crown &score) { total += score.Value; });
	});
	CHECK(total == 7);

	// The clock came with it: both write the same bytes now.
	ByteWriter again;
	REQUIRE(target.SaveWorld(back, again));
	CHECK(
		std::vector(again.Bytes().begin(), again.Bytes().end()) ==
		std::vector(writer.Bytes().begin(), writer.Bytes().end())
	);

	// Refused without leaving anything behind: a name already here, a name that
	// is not the one asked for, and bytes cut short.
	ByteReader taken(writer.Bytes());
	CHECK_FALSE(target.LoadWorld(taken, Name("arena")).IsValid());
	Universe empty;
	ByteReader misplaced(writer.Bytes());
	CHECK_FALSE(empty.LoadWorld(misplaced, Name("lobby")).IsValid());
	ByteReader cut(writer.Bytes().first(writer.Bytes().size() - 3));
	CHECK_FALSE(empty.LoadWorld(cut, Name("arena")).IsValid());
	CHECK(empty.Count() == 0);
}

TEST_CASE("a remote world changes host and keeps its handle", "[world][placement]") {
	Universe driver;
	const auto arena = driver.CreateRemote(Named("arena"), Name("host.a"));
	const auto here = driver.Create(Named("lobby"));
	CHECK(driver.MoveRemote(arena, Name("host.b")) == WorldStatus::Ok);
	CHECK(driver.HostOf(arena) == Name("host.b"));
	CHECK(driver.Find(Name("arena")) == arena);

	CHECK(driver.MoveRemote(arena, Name()) == WorldStatus::NoName);
	CHECK(driver.MoveRemote(here, Name("host.b")) == WorldStatus::NoSuchWorld);
	CHECK_FALSE(driver.IsRemote(here));
	CHECK(driver.HostOf(arena) == Name("host.b"));
}
