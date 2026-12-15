// Cells on the disk for one run: they come back whole, a disk that will not take
// them loses none, and nothing of the run is left or wrongly deleted.

#include <engine/parallel/FileLock.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellSpill.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.world.cellspill")
TEST_DEPENDS("engine.parallel.tasks")

using engine::world::CellSpill;
using engine::world::SpilledCell;

namespace {
	namespace fs = std::filesystem;
	using Bytes = std::vector<std::byte>;

	struct Scratch {
		fs::path Root;
		explicit Scratch(const char *name) : Root(fs::temp_directory_path() / name) {
			std::error_code ignored;
			fs::remove_all(Root, ignored);
			fs::create_directories(Root);
		}
		~Scratch() {
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}
		size_t Entries() const {
			return static_cast<size_t>(std::distance(fs::directory_iterator(Root), fs::directory_iterator()));
		}
	};

	Bytes Filled(size_t size, int salt) {
		Bytes bytes(size);
		for (size_t at = 0; at < size; at++)
			bytes[at] = static_cast<std::byte>((at * 31 + static_cast<size_t>(salt)) & 0xFF);
		return bytes;
	}

	// Waits for the background tasks, whether or not the process has workers.
	template <class Done> bool Wait(CellSpill &spill, Done done) {
		for (int turn = 0; turn < 5'000 && !done(); turn++) {
			spill.Poll();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return done();
	}

	size_t CellsIn(const fs::path &directory) {
		size_t cells = 0;
		for (const fs::directory_entry &entry : fs::directory_iterator(directory))
			cells += entry.path().extension() == ".cell" ? 1 : 0;
		return cells;
	}

	void Touch(const fs::path &file) {
		std::ofstream(file) << "x";
	}
}

TEST_CASE("a cell put away comes back whole, and its run leaves nothing", "[world][streaming]") {
	const Scratch scratch("atomic-cell-spill-test-whole");
	std::shared_ptr<SpilledCell> last;
	{
		CellSpill spill({.Root = scratch.Root});
		CHECK(spill.Accepts());
		CHECK(scratch.Entries() == 0);
		std::vector<std::shared_ptr<SpilledCell>> cells;
		for (int at = 0; at < 8; at++) {
			Bytes bytes = Filled(static_cast<size_t>(at) * 5'000, at);
			cells.push_back(spill.Put(bytes));
			REQUIRE(cells.back() != nullptr);
			CHECK(bytes.empty());
			// Asked for before the disk has it.
			Bytes read;
			REQUIRE(cells.back()->Read(read));
			CHECK(read == Filled(static_cast<size_t>(at) * 5'000, at));
		}
		CHECK(spill.Statistics().Cells == 8);
		CHECK(spill.Statistics().Bytes == 28 * 5'000);
		const fs::path directory = spill.Directory();
		CHECK(directory.parent_path() == scratch.Root);
		REQUIRE(Wait(spill, [&] { return fs::exists(directory / "7.cell") && CellsIn(directory) == 8; }));
		cells[3]->ReadAhead();
		REQUIRE(Wait(spill, [&] {
			std::error_code ignored;
			return fs::file_size(directory / "3.cell", ignored) == 15'000;
		}));
		for (int round = 0; round < 2; round++) {
			for (int at = 0; at < 8; at++) {
				Bytes read;
				REQUIRE(cells[static_cast<size_t>(at)]->Read(read));
				CHECK(read == Filled(static_cast<size_t>(at) * 5'000, at));
			}
			cells[3]->Cool();
		}
		// A run in progress is nobody's leftover.
		CHECK(CellSpill::WipeLeftovers(scratch.Root) == 0);
		last = cells[2];
		cells.clear();
		REQUIRE(Wait(spill, [&] { return CellsIn(directory) == 1; }));
		CHECK(spill.Statistics().Cells == 1);
		CHECK(spill.Statistics().Bytes == 10'000);
	}
	Bytes read;
	REQUIRE(last->Read(read));
	CHECK(read == Filled(10'000, 2));
	last.reset();
	CHECK(scratch.Entries() == 0);
}

TEST_CASE("a disk that is full or broken keeps every byte", "[world][streaming]") {
	const Scratch scratch("atomic-cell-spill-test-full");
	CellSpill spill({.Root = scratch.Root, .MaximumBytes = 10'000});
	Bytes first = Filled(6'000, 1);
	Bytes second = Filled(6'000, 2);
	std::shared_ptr<SpilledCell> held = spill.Put(first);
	REQUIRE(held != nullptr);
	CHECK(spill.Accepts());
	CHECK(spill.Put(second) == nullptr);
	CHECK(second == Filled(6'000, 2));
	// It is not asked again for something of that size until there is room.
	CHECK_FALSE(spill.Accepts());
	held.reset();
	REQUIRE(Wait(spill, [&] { return spill.Accepts(); }));
	held = spill.Put(second);
	REQUIRE(held != nullptr);
	REQUIRE(Wait(spill, [&] { return spill.Statistics().Failures == 0 && CellsIn(spill.Directory()) == 1; }));

	// The directory goes from under it.
	std::error_code ignored;
	fs::remove_all(spill.Directory(), ignored);
	Bytes third = Filled(3'000, 3);
	const std::shared_ptr<SpilledCell> lost = spill.Put(third);
	REQUIRE(lost != nullptr);
	REQUIRE(Wait(spill, [&] { return lost->Failed(); }));
	Bytes read;
	REQUIRE(lost->Read(read));
	CHECK(read == Filled(3'000, 3));
	CHECK_FALSE(spill.Accepts());
	CHECK(spill.Statistics().Failures == 1);

	CellSpill nowhere({.Root = scratch.Root / "not" / "there"});
	Bytes kept = Filled(10, 4);
	CHECK(nowhere.Put(kept) == nullptr);
	CHECK(kept == Filled(10, 4));
	CHECK_FALSE(nowhere.Accepts());

	CHECK(engine::world::CellSpillBytes(3) == 3u << 20);
	CHECK(engine::world::CellSpillBytes(-1) == 0);
	CHECK_FALSE(CellSpill({.Root = scratch.Root, .MaximumBytes = 0}).Accepts());
}

TEST_CASE("only what a crashed run left is deleted", "[world][streaming]") {
	const Scratch scratch("atomic-cell-spill-test-wipe");
	const auto directory = [&](const char *name, std::initializer_list<const char *> files) {
		fs::create_directories(scratch.Root / name);
		for (const char *file : files)
			Touch(scratch.Root / name / file);
		return scratch.Root / name;
	};
	constexpr const char *LOCK = "atomic-cell-spill.lock";
	const fs::path crashed = directory("atomic-cell-spill-1-1", {LOCK, "0.cell", "12.cell"});
	const fs::path running = directory("atomic-cell-spill-1-2", {LOCK, "0.cell"});
	const fs::path foreign = directory("atomic-cell-spill-1-3", {LOCK, "0.cell", "thesis.txt"});
	const fs::path unmarked = directory("atomic-cell-spill-1-4", {"0.cell"});
	const fs::path other = directory("somebody-else", {LOCK, "0.cell"});
	const fs::path nested = directory("atomic-cell-spill-1-5", {LOCK});
	fs::create_directories(nested / "1.cell");
	std::error_code link;
	fs::create_directory_symlink(other, scratch.Root / "atomic-cell-spill-1-6", link);
	const auto lock = engine::parallel::FileLock::TakeExisting(running / LOCK);
	REQUIRE(lock);
	CHECK_FALSE(engine::parallel::FileLock::Take(running / LOCK));

	CHECK(CellSpill::WipeLeftovers(scratch.Root) == 1);
	CHECK_FALSE(fs::exists(crashed));
	CHECK(fs::exists(running / "0.cell"));
	CHECK(fs::exists(foreign / "0.cell"));
	CHECK(fs::exists(foreign / "thesis.txt"));
	CHECK(fs::exists(unmarked / "0.cell"));
	CHECK(fs::exists(other / "0.cell"));
	CHECK(fs::exists(nested / "1.cell"));
	CHECK(CellSpill::WipeLeftovers(scratch.Root / "missing") == 0);
}
