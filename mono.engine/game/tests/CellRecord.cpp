// What a streamed world remembers between two runs: what changed in its cells,
// what is gone, and nothing about what is as it was authored.

#include "CellWorld.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/game/CellRecord.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <map>

TEST_SUITE_ID("engine.game.cellrecord")
TEST_DEPENDS("engine.game.cellbake")

using namespace engine;
using namespace engine::game;
using celltest::CellWorld;
using core::Name;
using core::Vector3;
using ecs::Entity;
using ecs::NULL_ENTITY;
using world::CellCoordinate;

namespace {
	// Where records live between two runs.
	struct Disk {
		std::map<std::string, std::vector<std::byte>> Kept;

		void Take(ecs::Store &store) {
			for (CellRecordBytes &record : TakeCellRecords(store))
				Kept[record.Key] = std::move(record.Bytes);
		}
		std::vector<CellRecordBytes> All() const {
			std::vector<CellRecordBytes> all;
			for (const auto &[key, bytes] : Kept)
				all.push_back({key, bytes});
			return all;
		}
		CellRecord Read(const std::string &key) const {
			CellRecord record;
			REQUIRE(CellRecord::Read(Kept.at(key), record) == CellRecordStatus::Ok);
			return record;
		}
	};

	// One run of the server: the world file, with the records laid over it.
	struct Run : CellWorld {
		CellRecordReport Report;

		// @param outpost Whether the world file has a cell a thousand kilometres out.
		explicit Run(const Disk &disk, bool outpost = false) {
			Populate();
			if (outpost) (void)Part("Beacon", Workspace, {999'427.0f, 5.0f, 5.0f});
			REQUIRE(Set(scene::WorldStreamingServiceOf(World), "Simulation", core::Name("PersistAndUnload")));
			(void)scene::DeclareCells(World);
			std::string error;
			REQUIRE(OpenCellRecords(World, "Town", disk.All(), Report, error));
			INFO(error);
		}
		Entity Find(std::string_view name) const {
			Entity found;
			World.EachDescendant(Workspace, [&](Entity row) {
				if (World.InstanceNameOf(row) == core::Name(name)) found = row;
			});
			return found;
		}
		Vector3 At(std::string_view name) const {
			const Entity found = Find(name);
			REQUIRE(found != NULL_ENTITY);
			return World.Get<scene::Transform>(found)->Frame.Position;
		}
		Entity Pointed(Entity holder) const {
			Entity value;
			REQUIRE(World.GetProperty(holder, core::Name("Value"), &value, sizeof(value)));
			return value;
		}
		void Stop(Disk &disk) {
			REQUIRE(scene::RecordEveryCell(World, RecordCell));
			disk.Take(World);
		}
	};
}

TEST_CASE("a cell is the same after a restart, and only what changed is kept", "[game][streaming]") {
	Disk disk;
	{
		Run first(disk);
		CHECK(first.Report.Records == 0);
		first.Stop(disk);
		// Nothing changed, so nothing is written.
		CHECK(disk.Kept.empty());

		REQUIRE(first.Set(first.Near, "Position", Vector3{6.0f, 5.0f, 5.0f}));
		first.World.DestroyInstance(first.Find("House"));
		const Entity crate = first.Part("Crate", first.Workspace, {26.0f, 5.0f, 5.0f});
		const Entity note = first.Make("ObjectValue", "Note", crate);
		REQUIRE(first.World.RestoreReference(note, Name("Value"), first.Near));
		ecs::AttributeValue coins;
		coins.Type = ecs::PropertyType::Double;
		coins.Double = 12.0;
		REQUIRE(ecs::SetAttribute(first.World, crate, Name("Coins"), coins));
		first.Stop(disk);
	}
	REQUIRE(disk.Kept.size() == 3);
	const CellRecord gone = disk.Read("Town/cell/-1/0/0");
	CHECK(gone.Entries.empty());
	CHECK(gone.Removed == std::vector<std::string>{"Workspace/House@-1,0,0"});
	const CellRecord made = disk.Read("Town/cell/2/0/0");
	REQUIRE(made.Entries.size() == 1);
	CHECK(made.Entries[0].Origin == "#1");
	CHECK(made.Entries[0].Parent == "Workspace");
	REQUIRE(made.Entries[0].References.size() == 1);
	CHECK(made.Entries[0].References[0].Target.Origin == "Workspace/Near@0,0,0");
	// The hut did not change, so the record does not speak of it.
	REQUIRE(disk.Read("Town/cell/0/0/0").Entries.size() == 1);

	{
		Run second(disk);
		CHECK(second.Report.Records == 3);
		CHECK(second.Report.Restored == 2);
		CHECK(second.Report.Removed == 1);
		CHECK(second.At("Near").X == 6.0f);
		CHECK(second.Find("House") == NULL_ENTITY);
		CHECK(second.Find("Hut") != NULL_ENTITY);
		const Entity crate = second.Find("Crate");
		ecs::AttributeValue coins;
		REQUIRE(ecs::GetAttribute(second.World, crate, Name("Coins"), coins));
		CHECK(coins.Double == 12.0);
		// Both what was put back and what never left refer to the new one.
		CHECK(second.Pointed(second.Find("Note")) == second.Find("Near"));
		CHECK(second.Pointed(second.Find("Pointer")) == second.Find("Near"));

		// A second stop says the same again.
		const std::vector<CellRecordEntry> before = made.Entries;
		second.Stop(disk);
		CHECK(disk.Read("Town/cell/2/0/0").Entries == before);
		CHECK(disk.Read("Town/cell/-1/0/0").Removed == gone.Removed);

		// The crate goes to another cell, and the server dies after writing only
		// that one down.
		REQUIRE(second.Set(crate, "Position", Vector3{4.0f, 5.0f, 5.0f}));
		const std::vector<Entity> here{second.Find("Near"), second.Find("Hut"), crate};
		REQUIRE(RecordCell(second.World, {0, 0, 0}, here));
		disk.Take(second.World);
	}
	{
		Run third(disk);
		CHECK(third.At("Crate").X == 4.0f);
		size_t crates = 0;
		third.World.EachDescendant(third.Workspace, [&](Entity row) {
			crates += third.World.InstanceNameOf(row) == Name("Crate");
		});
		CHECK(crates == 1);

		// Gone for good, though the record of the cell it was in first still has
		// it. A new one does not take its name.
		third.World.DestroyInstance(third.Find("Crate"));
		const Entity barrel = third.Part("Barrel", third.Workspace, {3.0f, 5.0f, 5.0f});
		const std::vector<Entity> here{third.Find("Near"), third.Find("Hut"), barrel};
		REQUIRE(RecordCell(third.World, {0, 0, 0}, here));
		disk.Take(third.World);
	}
	Run fourth(disk);
	CHECK(fourth.Find("Crate") == NULL_ENTITY);
	CHECK(fourth.Find("Barrel") != NULL_ENTITY);

	// The ledger is part of the world, so a copy of it names things the same.
	core::ByteWriter writer;
	REQUIRE(fourth.World.Save(writer));
	ecs::Store copy("Town");
	core::ByteReader reader(writer.Bytes());
	REQUIRE(copy.Load(reader));
	REQUIRE(copy.Resource<CellLedger>() != nullptr);
	CHECK(copy.Resource<CellLedger>()->Tracked == fourth.World.Resource<CellLedger>()->Tracked);
}

TEST_CASE("a record is in its place wherever the origin was and is", "[game][streaming]") {
	// A thousand kilometres, where a float holds six centimetres.
	constexpr std::array<int64_t, 3> OUT{976, 0, 0};
	constexpr std::array<int64_t, 3> HOME{-976, 0, 0};
	Disk disk;
	{
		Run first(disk);
		REQUIRE(world::ShiftWorldOrigin(first.World, {3, 0, -2}));
		first.Stop(disk);
		// Nothing but the origin changed.
		CHECK(disk.Kept.empty());

		REQUIRE(first.Set(first.Near, "Position", Vector3{6.1234f - 3'072.0f, 5.0f, 5.0f + 2'048.0f}));
		const float kept = first.At("Near").X + 3'072.0f;
		first.Stop(disk);
		CHECK(disk.Kept.size() == 1);
		const CellRecord moved = disk.Read("Town/cell/0/0/0");
		CHECK(moved.Origin == std::array<double, 3>{3'072.0, 0.0, -2'048.0});
		CHECK(std::to_integer<int>(disk.Kept.at("Town/cell/0/0/0")[4]) == CellRecord::VERSION);
		Run second(disk);
		CHECK(second.Report.Restored == 1);
		CHECK(second.At("Near").X == kept);
		CHECK(second.At("Near").Z == 5.0f);
		// And back at zero it is written as it always was.
		second.Stop(disk);
		CHECK(std::to_integer<int>(disk.Kept.at("Town/cell/0/0/0")[4]) == CellRecord::VERSION_AT_ZERO);
	}
	disk.Kept.clear();
	{
		// What changed by the zero is written from far out and loses no bit, and
		// so does what was made out there.
		Run first(disk, true);
		REQUIRE(first.Set(first.Near, "Position", Vector3{6.1234f, 5.0f, 5.0f}));
		REQUIRE(world::ShiftWorldOrigin(first.World, OUT));
		(void)first.Part("Crate", first.Workspace, {3.0123f, 5.0f, 5.0f});
		first.Stop(disk);
		CHECK(disk.Kept.size() == 2);
	}
	Run second(disk, true);
	CHECK(second.Report.Restored == 2);
	CHECK(second.At("Near").X == 6.1234f);
	REQUIRE(world::ShiftWorldOrigin(second.World, OUT));
	CHECK(second.At("Crate").X == 3.0123f);
	REQUIRE(world::ShiftWorldOrigin(second.World, HOME));
	CHECK(second.At("Near").X == 6.1234f);

	CellRecord record = disk.Read("Town/cell/0/0/0");
	core::ByteWriter writer;
	record.Origin[1] = std::numeric_limits<double>::infinity();
	CHECK_FALSE(CellRecord::Write(writer, record));
	record.Origin[1] = 1e18;
	CHECK(record.Validate() == CellRecordStatus::OverLimit);
}

TEST_CASE("a record that cannot be read is kept, and its cell stays loaded", "[game][streaming]") {
	Disk disk;
	{
		Run first(disk);
		REQUIRE(first.Set(first.Near, "Position", Vector3{6.0f, 5.0f, 5.0f}));
		REQUIRE(first.Set(first.Find("Rock"), "Transparency", 0.5f));
		first.Stop(disk);
	}
	const std::string key = "Town/cell/0/0/0";
	const std::vector<std::byte> whole = disk.Kept.at(key);
	CellRecord read;
	for (size_t size = 0; size < whole.size(); size += 1 + size / 7)
		CHECK(CellRecord::Read(std::span(whole).first(size), read) != CellRecordStatus::Ok);
	for (size_t at = 0; at < whole.size(); at += 1 + at / 7) {
		std::vector<std::byte> bent = whole;
		bent[at] ^= std::byte{0x41};
		CHECK(CellRecord::Read(bent, read) != CellRecordStatus::Ok);
	}
	std::vector<std::byte> newer = whole;
	newer[4] = std::byte{CellRecord::VERSION + 1};
	CHECK(CellRecord::Read(newer, read) == CellRecordStatus::UnsupportedVersion);

	disk.Kept[key] = newer;
	// Another world's records are none of this one's business.
	disk.Kept["Village/cell/2/0/0"] = newer;
	Run second(disk);
	CHECK(second.Report.Unreadable == 1);
	CHECK(second.Report.Records == 1);
	CHECK(second.At("Near").X == 5.0f);
	const std::vector<Entity> here{second.Find("Near")};
	CHECK_FALSE(RecordCell(second.World, {0, 0, 0}, here));
	CHECK(TakeCellRecords(second.World).empty());
	CHECK(RecordCell(second.World, {2, 0, 0}, std::vector<Entity>{second.Find("Rock")}));

	// What the world file no longer has does not come back through a record.
	disk.Kept = {{"Town/cell/2/0/0", disk.Kept.at("Town/cell/2/0/0")}};
	CellWorld changed;
	(void)changed.Part("Boulder", changed.Workspace, {25.0f, 5.0f, 5.0f});
	REQUIRE(
		changed.Set(scene::WorldStreamingServiceOf(changed.World), "Simulation", Name("PersistAndUnload"))
	);
	(void)scene::DeclareCells(changed.World);
	CellRecordReport report;
	std::string error;
	REQUIRE(OpenCellRecords(changed.World, "Town", disk.All(), report, error));
	CHECK(report.Orphaned == 1);
	CHECK(report.Restored == 0);
}
